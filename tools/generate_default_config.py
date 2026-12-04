"""Generate compile-time read-only default configuration tables from reviewed XML."""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import xml.etree.ElementTree as ET


FNV1A_OFFSET = 14695981039346656037
FNV1A_PRIME = 1099511628211
MASK64 = (1 << 64) - 1
CHUNK_BYTES = 12000


def fnv1a_bytes(data: bytes, seed: int = FNV1A_OFFSET) -> int:
    h = seed
    for b in data:
        h ^= b
        h = (h * FNV1A_PRIME) & MASK64
    return h


def escape_cpp_narrow(text: str) -> str:
    raw = text.encode("utf-8")
    out = ['"']
    for b in raw:
        if b == 0x5C:
            out.append("\\\\")
        elif b == 0x22:
            out.append('\\"')
        elif b == 0x0A:
            out.append("\\n")
        elif b == 0x0D:
            out.append("\\r")
        elif b == 0x09:
            out.append("\\t")
        elif 0x20 <= b < 0x7F:
            out.append(chr(b))
        else:
            out.append(f"\\{b:03o}")
    out.append('"')
    return "".join(out)


def escape_cpp_wide(text: str) -> str:
    out = ['L"']
    for ch in text:
        code = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif 0x20 <= code < 0x7F:
            out.append(ch)
        elif code <= 0xFFFF:
            out.append(f"\\u{code:04x}")
        else:
            cp = code - 0x10000
            hi = 0xD800 + (cp >> 10)
            lo = 0xDC00 + (cp & 0x3FF)
            out.append(f"\\u{hi:04x}\\u{lo:04x}")
    out.append('"')
    return "".join(out)


def split_utf8_chunks(text: str) -> list[str]:
    raw = text.encode("utf-8")
    if len(raw) <= CHUNK_BYTES:
        return [text]
    chunks: list[str] = []
    start = 0
    while start < len(raw):
        end = min(start + CHUNK_BYTES, len(raw))
        while end < len(raw) and (raw[end] & 0xC0) == 0x80:
            end -= 1
        chunks.append(raw[start:end].decode("utf-8"))
        start = end
    return chunks


def append_hex(value: int) -> str:
    if value <= 0xFFFFFF:
        return f"{value:06X}"
    return f"{value:X}"


def theme_style_value(legacy: str | None, patch: dict | None, fallbacks: dict[str, dict], style_id: str) -> str:
    result = legacy or ""
    p = patch
    if p is None and "." in style_id:
        prefix, suffix = style_id.split(".", 1)
        fallback_map = {
            "escapesequence": "string",
            "formatspecifier": "string",
            "macro": "preprocessor",
            "taskmarker": "comment",
            "formattedstring": "string",
            "triplequotedfstring": "triplequotedstring",
            "rawstring": "string",
            "bytes": "string",
            "triplequotedbytes": "triplequotedstring",
            "templateliteral": "string",
            "functiondefinition": "function",
        }
        target = fallback_map.get(suffix)
        if target is not None:
            p = fallbacks.get(f"{prefix}.{target}")
    if p is None:
        return result
    if p["fg"] is not None:
        result += f"; fore:#{append_hex(p['fg'])}"
    elif p["clearFg"]:
        result += "; fore:inherit"
    if p["bg"] is not None:
        result += f"; back:#{append_hex(p['bg'])}"
    elif p["clearBg"]:
        result += "; back:inherit"
    if p["font"] is not None:
        result += f"; font:{p['font']}"
    if p["size"] is not None:
        result += f"; size:{p['size']}"
    if p["deco"] is not None:
        flags = p["deco"]
        result += f"; bold:{1 if (flags & 1) else 0}; italic:{1 if (flags & 2) else 0}; underline:{1 if (flags & 4) else 0}"
    return result


def parse_theme(path: Path) -> tuple[str, int, list[dict]]:
    raw_text = path.read_text(encoding="utf-8-sig")
    root = ET.fromstring(raw_text)
    if root.tag != "theme" or root.get("version") != "1":
        raise ValueError(f"Unsupported theme XML: {path}")
    name = root.get("name", path.stem)
    # Match XmlLite 1-based line and local-name start column for <style ...>.
    positions: list[tuple[int, int]] = []
    for line_no, line_text in enumerate(raw_text.splitlines(), 1):
        for match in re.finditer(r"<\s*(style)\b", line_text):
            positions.append((line_no, match.start(1) + 1))

    styles_by_id: dict[str, dict] = {}
    legacy_by_id: dict[str, str] = {}
    entries: list[dict] = []
    style_idx = 0
    for child in root:
        if child.tag != "style":
            raise ValueError(f"Unexpected tag {child.tag} in default theme {path}")
        style_id = child.get("id", "")
        line_no, col_no = positions[style_idx]
        style_idx += 1
        if child.get("inherit") == "true":
            continue
        fg_attr = child.get("fg")
        bg_attr = child.get("bg")
        font_attr = child.get("font")
        size_attr = child.get("size")
        deco_attr = child.get("decorations")
        clear_attr = child.get("clear")
        legacy_attr = child.get("legacy")

        patch = {
            "fg": int(fg_attr, 16) if fg_attr else None,
            "bg": int(bg_attr, 16) if bg_attr else None,
            "clearFg": False,
            "clearBg": False,
            "font": font_attr if font_attr is not None else None,
            "size": int(size_attr) if size_attr else None,
            "deco": int(deco_attr) if deco_attr else None,
        }
        if clear_attr is not None:
            for field in clear_attr.split(","):
                if field == "fg":
                    patch["fg"] = None
                    patch["clearFg"] = True
                elif field == "bg":
                    patch["bg"] = None
                    patch["clearBg"] = True
                elif field == "font":
                    patch["font"] = ""
                elif field == "size":
                    patch["size"] = 0
                elif field == "decorations":
                    patch["deco"] = 0
                else:
                    raise ValueError(f"Unknown clear field {field}")
        styles_by_id[style_id] = patch
        if legacy_attr is not None:
            legacy_by_id[style_id] = legacy_attr
        entries.append({
            "id": style_id,
            "patch": patch,
            "legacy": legacy_attr,
            "line": line_no,
            "column": col_no,
        })

    version = FNV1A_OFFSET
    for style_id in sorted(styles_by_id):
        version = fnv1a_bytes(style_id.encode("utf-8"), version)
        styled = theme_style_value(legacy_by_id.get(style_id), styles_by_id[style_id], styles_by_id, style_id)
        if styled:
            version = fnv1a_bytes(styled.encode("utf-8"), version)
    return name, version, entries


def generate_header(languages_path: Path, light_path: Path, dark_path: Path, output_path: Path) -> None:
    lang_bytes = languages_path.read_bytes()
    light_bytes = light_path.read_bytes()
    dark_bytes = dark_path.read_bytes()

    lang_root = ET.fromstring(lang_bytes.decode("utf-8-sig"))
    if lang_root.tag != "languages" or lang_root.get("version") != "1":
        raise ValueError("Unsupported languages schema")

    languages: list[dict | None] = [None] * 90
    dialects: list[dict] = []
    span_decls: list[str] = []
    span_counter = 0

    def make_span(text: str | None) -> str:
        nonlocal span_counter
        if text is None:
            return "{0, nullptr}"
        chunks = split_utf8_chunks(text)
        name = f"kSpan_{span_counter}"
        span_counter += 1
        literals = ", ".join(f"std::string_view({escape_cpp_narrow(c)}, {len(c.encode('utf-8'))})" for c in chunks)
        span_decls.append(f"inline constexpr std::string_view {name}[] = {{{literals}}};")
        return f"{{{len(chunks)}, {name}}}"

    for node in lang_root:
        if node.tag == "dialectCompletion":
            command = int(node.get("command"))
            slots = [None, None, None, None]
            for slot in node:
                idx = int(slot.get("index"))
                if slot.get("null") != "true":
                    slots[idx] = slot.text or ""
            dialects.append({"command": command, "slots": slots})
        elif node.tag == "language":
            idx = int(node.get("legacyIndex"))
            lang_id = node.get("id")
            values = {f.get("name"): int(f.get("value")) for f in node.findall("field")}
            name_text = node.findtext("name") or ""
            ext_node = node.find("extensions")
            ext_text = "" if ext_node is None or ext_node.get("null") == "true" else (ext_node.text or "")

            kw_slots: list[str | None] = [None] * 16
            for slot in node.findall("keywords/slot"):
                i = int(slot.get("index"))
                if slot.get("null") != "true":
                    kw_slots[i] = slot.text or ""

            styles = []
            for st in node.findall("styles/style"):
                styles.append({
                    "id": st.get("id"),
                    "name": st.get("name"),
                    "value": st.text or "",
                    "packed": int(st.get("packed")),
                    "rid": int(st.get("rid")),
                    "nameLength": int(st.get("nameLength")),
                })

            extra_slots: list[str | None] = [None] * 4
            for slot in node.findall("completionExtras/slot"):
                i = int(slot.get("index"))
                if slot.get("null") != "true":
                    extra_slots[i] = slot.text or ""

            categories = []
            for cat in node.findall("categories/category"):
                categories.append({
                    "id": cat.get("id"),
                    "group": cat.get("group"),
                    "native": int(cat.get("native")),
                })

            variants_node = node.find("variants")
            default_dialect = int(variants_node.get("default"))
            default_command = int(variants_node.get("defaultCommand"))
            variants = []
            for var in variants_node.findall("variant"):
                variants.append({
                    "id": var.get("id"),
                    "command": int(var.get("command")),
                    "parameter": int(var.get("parameter")),
                    "extensions": var.get("extensions", ""),
                })

            aliases = [a.text for a in node.findall("aliases/alias") if a.text]

            ignored_keys = {"iStyleTheme", "bStyleChanged", "iFavoriteOrder", "iNameLen", "bUseDefaultCodeStyle"}
            rules_parts = []
            for k in sorted(values):
                if k not in ignored_keys:
                    rules_parts.append(f"{k}={values[k]};")
            rules_parts.append(f"dialect={default_dialect}")
            for v in variants:
                rules_parts.append(f"{v['id']}{v['command']}{v['parameter']}")
            for w in kw_slots:
                rules_parts.append(("value:" + w if w is not None else "null") + "\0")
            for w in extra_slots:
                rules_parts.append(("value:" + w if w is not None else "null") + "\0")
            rules_version = fnv1a_bytes("".join(rules_parts).encode("utf-8"))

            languages[idx] = {
                "id": lang_id,
                "values": values,
                "name": name_text,
                "extensions": ext_text,
                "keywords": kw_slots,
                "styles": styles,
                "extraWords": extra_slots,
                "categories": categories,
                "defaultDialect": default_dialect,
                "defaultCommand": default_command,
                "variants": variants,
                "aliases": aliases,
                "rulesVersion": rules_version,
            }

    if any(x is None for x in languages):
        raise ValueError("Missing language index in default.xml")

    snapshot_rules = FNV1A_OFFSET
    for lang in languages:
        snapshot_rules = fnv1a_bytes(f"{lang['rulesVersion']}{lang['id']}".encode("utf-8"), snapshot_rules)

    light_name, light_version, light_entries = parse_theme(light_path)
    dark_name, dark_version, dark_entries = parse_theme(dark_path)

    lines: list[str] = [
        "#pragma once",
        "#include <array>",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <optional>",
        "#include <string>",
        "#include <string_view>",
        "",
        "namespace multipad4::generated {",
        "struct TextSpan {",
        "    size_t count;",
        "    const std::string_view* parts;",
        "};",
        "inline void AssignOptionalText(std::optional<std::string>& dst, const TextSpan& span) {",
        "    if (!span.count) {",
        "        dst.reset();",
        "        return;",
        "    }",
        "    if (span.count == 1) {",
        "        dst.emplace(span.parts[0]);",
        "        return;",
        "    }",
        "    size_t total = 0;",
        "    for (size_t i = 0; i < span.count; ++i) total += span.parts[i].size();",
        "    std::string combined;",
        "    combined.reserve(total);",
        "    for (size_t i = 0; i < span.count; ++i) combined.append(span.parts[i]);",
        "    dst = std::move(combined);",
        "}",
        "struct LangStyle {",
        "    unsigned iStyle, rid, iNameLen;",
        "    std::wstring_view id, name, value;",
        "    std::string_view utf8Id;",
        "};",
        "struct LangCategory {",
        "    std::string_view id, group;",
        "    unsigned nativeStyle;",
        "};",
        "struct LangVariant {",
        "    std::string_view id;",
        "    int command, parameter;",
        "    std::wstring_view extensions;",
        "};",
        "struct LangDef {",
        "    std::string_view id;",
        "    int defaultDialect, defaultCommand;",
        "    uint64_t rulesVersion;",
        "    int iLexer, rid;",
        "    unsigned lexerAttr, defaultTabWidth, defaultIndentWidth, defaultFoldLevelMask, defaultFoldIgnoreInner;",
        "    unsigned escapeCharacterStart, escapeCharacterStyle, formatSpecifierStyle, autoIdentWordStyle;",
        "    unsigned characterLiteralStyle, noneSingleQuotedStyle, operatorStyle, operatorStyle2;",
        "    uint64_t keywordAttr;",
        "    unsigned commentStyleMarker, stringStyleFirst, stringStyleLast, keywordCount;",
        "    unsigned iStyleTheme, bStyleChanged, bUseDefaultCodeStyle, iFavoriteOrder, iStyleCount, iNameLen;",
        "    std::wstring_view name, extensions;",
        "    std::array<TextSpan, 16> keywords;",
        "    std::array<TextSpan, 4> extraWords;",
        "    const LangStyle* styles;",
        "    size_t styleCount;",
        "    const LangCategory* categories;",
        "    size_t categoryCount;",
        "    const LangVariant* variants;",
        "    size_t variantCount;",
        "    const std::wstring_view* aliases;",
        "    size_t aliasCount;",
        "};",
        "struct DialectDef {",
        "    int command;",
        "    std::array<TextSpan, 4> slots;",
        "};",
        "struct ThemeStyleDef {",
        "    std::string_view id;",
        "    bool hasFg, hasBg, clearFg, clearBg, hasFont, hasSize, hasDeco, hasLegacy;",
        "    uint32_t fg, bg;",
        "    std::wstring_view font;",
        "    int size;",
        "    unsigned deco;",
        "    std::wstring_view legacy;",
        "    unsigned line, column;",
        "};",
        "struct ThemeDef {",
        "    std::wstring_view name;",
        "    uint64_t version;",
        "    const ThemeStyleDef* styles;",
        "    size_t styleCount;",
        "};",
        f"inline constexpr size_t kLanguagesXmlSize = {len(lang_bytes)};",
        f"inline constexpr uint64_t kLanguagesXmlFnv1a = {fnv1a_bytes(lang_bytes)}ULL;",
        f"inline constexpr size_t kLightThemeXmlSize = {len(light_bytes)};",
        f"inline constexpr uint64_t kLightThemeXmlFnv1a = {fnv1a_bytes(light_bytes)}ULL;",
        f"inline constexpr size_t kDarkThemeXmlSize = {len(dark_bytes)};",
        f"inline constexpr uint64_t kDarkThemeXmlFnv1a = {fnv1a_bytes(dark_bytes)}ULL;",
        f"inline constexpr uint64_t kSnapshotRulesVersion = {snapshot_rules}ULL;",
    ]

    # Build language spans first so kSpan_* declarations precede kLanguages.
    lang_rows: list[str] = []
    per_lang_arrays: list[str] = []
    for idx, lang in enumerate(languages):
        v = lang["values"]
        st_name = f"kLangStyles_{idx}"
        per_lang_arrays.append(f"inline constexpr LangStyle {st_name}[] = {{")
        for st in lang["styles"]:
            per_lang_arrays.append(
                f"    {{{st['packed']}u, {st['rid']}u, {st['nameLength']}u, "
                f"{escape_cpp_wide(st['id'])}, {escape_cpp_wide(st['name'])}, {escape_cpp_wide(st['value'])}, "
                f"{escape_cpp_narrow(st['id'])}}},"
            )
        per_lang_arrays.append("};")

        cat_name = "nullptr"
        if lang["categories"]:
            cat_name = f"kLangCats_{idx}"
            per_lang_arrays.append(f"inline constexpr LangCategory {cat_name}[] = {{")
            for cat in lang["categories"]:
                per_lang_arrays.append(
                    f"    {{{escape_cpp_narrow(cat['id'])}, {escape_cpp_narrow(cat['group'])}, {cat['native']}u}},"
                )
            per_lang_arrays.append("};")

        var_name = "nullptr"
        if lang["variants"]:
            var_name = f"kLangVars_{idx}"
            per_lang_arrays.append(f"inline constexpr LangVariant {var_name}[] = {{")
            for var in lang["variants"]:
                per_lang_arrays.append(
                    f"    {{{escape_cpp_narrow(var['id'])}, {var['command']}, {var['parameter']}, {escape_cpp_wide(var['extensions'])}}},"
                )
            per_lang_arrays.append("};")

        alias_name = "nullptr"
        if lang["aliases"]:
            alias_name = f"kLangAliases_{idx}"
            alias_elems = ", ".join(escape_cpp_wide(a) for a in lang["aliases"])
            per_lang_arrays.append(f"inline constexpr std::wstring_view {alias_name}[] = {{{alias_elems}}};")

        kw_spans = ", ".join(make_span(w) for w in lang["keywords"])
        extra_spans = ", ".join(make_span(w) for w in lang["extraWords"])
        lang_rows.append(
            f"    {{{escape_cpp_narrow(lang['id'])}, {lang['defaultDialect']}, {lang['defaultCommand']}, "
            f"{lang['rulesVersion']}ULL, {v['iLexer']}, {v['rid']}, "
            f"{v['lexerAttr']}u, {v['defaultTabWidth']}u, {v['defaultIndentWidth']}u, "
            f"{v['defaultFoldLevelMask']}u, {v['defaultFoldIgnoreInner']}u, "
            f"{v['escapeCharacterStart']}u, {v['escapeCharacterStyle']}u, {v['formatSpecifierStyle']}u, "
            f"{v['autoIdentWordStyle']}u, {v['characterLiteralStyle']}u, {v['noneSingleQuotedStyle']}u, "
            f"{v['operatorStyle']}u, {v['operatorStyle2']}u, {v['keywordAttr']}ULL, "
            f"{v['commentStyleMarker']}u, {v['stringStyleFirst']}u, {v['stringStyleLast']}u, "
            f"{v['keywordCount']}u, {v['iStyleTheme']}u, {v['bStyleChanged']}u, {v['bUseDefaultCodeStyle']}u, "
            f"{v['iFavoriteOrder']}u, {v['iStyleCount']}u, {v['iNameLen']}u, "
            f"{escape_cpp_wide(lang['name'])}, {escape_cpp_wide(lang['extensions'])}, "
            f"{{{{{kw_spans}}}}}, {{{{{extra_spans}}}}}, "
            f"{st_name}, {len(lang['styles'])}, "
            f"{cat_name}, {len(lang['categories'])}, "
            f"{var_name}, {len(lang['variants'])}, "
            f"{alias_name}, {len(lang['aliases'])}}},"
        )

    dialect_rows: list[str] = []
    for d in dialects:
        slot_spans = ", ".join(make_span(s) for s in d["slots"])
        dialect_rows.append(f"    {{{d['command']}, {{{{{slot_spans}}}}}}},")

    lines.extend(span_decls)
    lines.extend(per_lang_arrays)
    lines.append("inline constexpr std::array<LangDef, 90> kLanguages = {{")
    lines.extend(lang_rows)
    lines.append("}};")
    lines.append(f"inline constexpr std::array<DialectDef, {len(dialects)}> kDialects = {{{{")
    lines.extend(dialect_rows)
    lines.append("}};")

    for label, t_name, t_ver, t_entries in [
        ("Light", light_name, light_version, light_entries),
        ("Dark", dark_name, dark_version, dark_entries),
    ]:
        arr_name = f"k{label}ThemeStyles"
        lines.append(f"inline constexpr ThemeStyleDef {arr_name}[] = {{")
        for e in t_entries:
            p = e["patch"]
            has_fg = "true" if p["fg"] is not None else "false"
            has_bg = "true" if p["bg"] is not None else "false"
            clr_fg = "true" if p["clearFg"] else "false"
            clr_bg = "true" if p["clearBg"] else "false"
            has_font = "true" if p["font"] is not None else "false"
            has_size = "true" if p["size"] is not None else "false"
            has_deco = "true" if p["deco"] is not None else "false"
            has_leg = "true" if e["legacy"] is not None else "false"
            fg_val = f"0x{p['fg']:06X}u" if p["fg"] is not None else "0u"
            bg_val = f"0x{p['bg']:06X}u" if p["bg"] is not None else "0u"
            font_val = escape_cpp_wide(p["font"] or "")
            size_val = str(p["size"] if p["size"] is not None else 0)
            deco_val = f"{p['deco'] if p['deco'] is not None else 0}u"
            leg_val = escape_cpp_wide(e["legacy"] or "")
            lines.append(
                f"    {{{escape_cpp_narrow(e['id'])}, {has_fg}, {has_bg}, {clr_fg}, {clr_bg}, "
                f"{has_font}, {has_size}, {has_deco}, {has_leg}, {fg_val}, {bg_val}, "
                f"{font_val}, {size_val}, {deco_val}, {leg_val}, {e['line']}u, {e['column']}u}},"
            )
        lines.append("};")
        lines.append(
            f"inline constexpr ThemeDef k{label}Theme = {{{escape_cpp_wide(t_name)}, {t_ver}ULL, {arr_name}, {len(t_entries)}}};"
        )

    lines.append("} // namespace multipad4::generated")
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--languages", type=Path, required=True)
    parser.add_argument("--light", type=Path, required=True)
    parser.add_argument("--dark", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    generate_header(args.languages, args.light, args.dark, args.output)


if __name__ == "__main__":
    main()
