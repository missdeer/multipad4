"""Compare reviewed product XML to every field of the compiled P0 baseline."""
from pathlib import Path
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parent.parent
baseline = ET.parse(root / "tests/baselines/lexer-catalog.xml").getroot()
product = ET.parse(root / "config/languages/default.xml").getroot()


def value(node):
    # Container indentation is editorial; leaf text, null and attributes are data.
    return node.tag, node.attrib, node.text if not len(node) else None, [value(child) for child in node]


languages = product.findall("language")
assert len(languages) == len(baseline.findall("language")) == 90
for source, target in zip(baseline.findall("language"), languages):
    assert source.get("id") == target.get("id")
    assert source.get("legacyIndex") == target.get("legacyIndex")
    # Keep slot indices and attributes, omit the old completion-only dictionaries.
    for slot in source.findall("keywords/slot"):
        if int(slot.get("attributes")) & 4:  # KeywordAttr_NoLexer
            slot.set("null", "true")
            slot.text = None
    for tag in ["field", "name", "extensions", "keywords", "styles"]:
        assert [value(node) for node in source.findall(tag)] == [value(node) for node in target.findall(tag)], (source.get("id"), tag)
    assert target.find("completionExtras") is None
    groups = {node.get("id"): int(node.get("packed")) for node in target.findall("styles/style")}
    ids = set()
    for category in target.findall("categories/category"):
        assert category.get("id") not in ids
        ids.add(category.get("id"))
        packed = groups[category.get("group")]
        styles = [packed & 255]
        packed >>= 8
        while packed:
            styles.append(packed & 255)
            packed >>= 8
        if int(category.get("native")) not in styles:
            assert category.get("group")==target.get("id")+".default"
            assert category.get("id").split(".")[-1] in {"identifier","interface","enumeration"}
commands = set()
for language in languages:
    assert language.find('variants') is not None
    assert language.find('aliases') is not None
    for variant in language.findall('variants/variant'):
        command = int(variant.get('command'))
        assert command not in commands
        commands.add(command)
assert commands == set(range(40700, 40739))

assert product.find("dialectCompletion") is None
print("90 languages: all fields, lexer keywords and grouped styles match P0, no completion dictionaries")

# All shipped presets use the product schema, with no runtime format conversion.
themes = list((root / "config/themes").glob("*.xml"))
assert len(themes) == 24  # Two native defaults and 22 converted presets.
for file in themes:
    theme = ET.parse(file).getroot()
    assert theme.tag == "theme" and theme.get("version") == "1", file
    for style in theme.findall("style"):
        assert set(style.attrib) <= {"id", "fg", "bg", "font", "size", "decorations", "clear", "legacy", "inherit"}, file
print("24 shipped themes use native schema v1")

import tempfile
import sys
sys.path.insert(0, str(root / "tools"))
import generate_default_config

lang_path = root / "config/languages/default.xml"
light_path = root / "config/themes/light.xml"
dark_path = root / "config/themes/dark.xml"
with tempfile.TemporaryDirectory() as tmpdir:
    out_header = Path(tmpdir) / "GeneratedDefaultConfig.h"
    generate_default_config.generate_header(lang_path, light_path, dark_path, out_header)
    header_text = out_header.read_text(encoding="utf-8")
    assert f"kLanguagesXmlSize = {len(lang_path.read_bytes())};" in header_text
    assert f"kLightThemeXmlSize = {len(light_path.read_bytes())};" in header_text
    assert f"kDarkThemeXmlSize = {len(dark_path.read_bytes())};" in header_text
    assert "std::array<LangDef, 90> kLanguages" in header_text
    assert "kDialects" not in header_text and "extraWords" not in header_text
    assert "kLightTheme =" in header_text and "kDarkTheme =" in header_text
print("Generated default config header matches shipped default/light/dark XML metadata")
