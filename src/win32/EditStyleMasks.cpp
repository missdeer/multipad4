// Pairing and comment styles from the pinned notepad4 EditAutoC.cpp.
// Original notices and license are retained in 3rdparty/notepad4/License.txt.
#include "EditStyleMasks.h"
#include "../../3rdparty/notepad4/src/EditLexer.h"
#include <map>
#include "resource.h"
void EditStyleMasks::Initialize(const LanguageDefinition* pLex) noexcept
{
    switch (pLex->rid)
    {
    case NP2LEX_ACTIONSCRIPT:
    case NP2LEX_TYPESCRIPT:
        GenericTypeStyleMask[SCE_JS_CLASS >> 5] |= (1U << (SCE_JS_CLASS & 31));
        GenericTypeStyleMask[SCE_JS_INTERFACE >> 5] |= (1U << (SCE_JS_INTERFACE & 31));
        GenericTypeStyleMask[SCE_JS_ENUM >> 5] |= (1U << (SCE_JS_ENUM & 31));
        GenericTypeStyleMask[SCE_JS_WORD2 >> 5] |= (1U << (SCE_JS_WORD2 & 31));
        break;

    case NP2LEX_BASH:
        RawStringStyleMask[SCE_SH_STRING_SQ >> 5] |= (1U << (SCE_SH_STRING_SQ & 31));
        break;

    case NP2LEX_CANGJIE:
        CharacterPrefixMask['r' >> 5] |= (1 << ('r' & 31));
        RawStringStyleMask[SCE_CANGJIE_RAWSTRING_SQ >> 5] |= (1U << (SCE_CANGJIE_RAWSTRING_SQ & 31));
        RawStringStyleMask[SCE_CANGJIE_RAWSTRING_DQ >> 5] |= (1U << (SCE_CANGJIE_RAWSTRING_DQ & 31));
        GenericTypeStyleMask[SCE_CANGJIE_CLASS >> 5] |= (1U << (SCE_CANGJIE_CLASS & 31));
        GenericTypeStyleMask[SCE_CANGJIE_INTERFACE >> 5] |= (1U << (SCE_CANGJIE_INTERFACE & 31));
        GenericTypeStyleMask[SCE_CANGJIE_STRUCT >> 5] |= (1U << (SCE_CANGJIE_STRUCT & 31));
        GenericTypeStyleMask[SCE_CANGJIE_ENUM >> 5] |= (1U << (SCE_CANGJIE_ENUM & 31));
        GenericTypeStyleMask[SCE_CANGJIE_WORD2 >> 5] |= (1U << (SCE_CANGJIE_WORD2 & 31));
        break;

    case NP2LEX_CPP:
        CharacterPrefixMask['L' >> 5] |= (1 << ('L' & 31));
        CharacterPrefixMask['U' >> 5] |= (1 << ('U' & 31));
        CharacterPrefixMask['u' >> 5] |= (1 << ('u' & 31));
        RawStringStyleMask[SCE_C_STRINGRAW >> 5] |= (1U << (SCE_C_STRINGRAW & 31));
        RawStringStyleMask[SCE_C_COMMENTDOC_TAG >> 5] |= (1U << (SCE_C_COMMENTDOC_TAG & 31));
        GenericTypeStyleMask[SCE_C_CLASS >> 5] |= (1U << (SCE_C_CLASS & 31));
        GenericTypeStyleMask[SCE_C_INTERFACE >> 5] |= (1U << (SCE_C_INTERFACE & 31));
        GenericTypeStyleMask[SCE_C_STRUCT >> 5] |= (1U << (SCE_C_STRUCT & 31));
        GenericTypeStyleMask[SCE_C_WORD2 >> 5] |= (1U << (SCE_C_WORD2 & 31));
        break;

    case NP2LEX_CSHARP:
        RawStringStyleMask[SCE_CSHARP_VERBATIM_STRING >> 5] |= (1U << (SCE_CSHARP_VERBATIM_STRING & 31));
        RawStringStyleMask[SCE_CSHARP_INTERPOLATED_VERBATIM_STRING >> 5] |=
            (1U << (SCE_CSHARP_INTERPOLATED_VERBATIM_STRING & 31));
        RawStringStyleMask[SCE_CSHARP_RAWSTRING_SL >> 5] |= (1U << (SCE_CSHARP_RAWSTRING_SL & 31));
        RawStringStyleMask[SCE_CSHARP_INTERPOLATED_RAWSTRING_SL >> 5] |=
            (1U << (SCE_CSHARP_INTERPOLATED_RAWSTRING_SL & 31));
        RawStringStyleMask[SCE_CSHARP_RAWSTRING_ML >> 5] |= (1U << (SCE_CSHARP_RAWSTRING_ML & 31));
        RawStringStyleMask[SCE_CSHARP_INTERPOLATED_RAWSTRING_ML >> 5] |=
            (1U << (SCE_CSHARP_INTERPOLATED_RAWSTRING_ML & 31));
        GenericTypeStyleMask[SCE_CSHARP_CLASS >> 5] |= (1U << (SCE_CSHARP_CLASS & 31));
        GenericTypeStyleMask[SCE_CSHARP_INTERFACE >> 5] |= (1U << (SCE_CSHARP_INTERFACE & 31));
        GenericTypeStyleMask[SCE_CSHARP_STRUCT >> 5] |= (1U << (SCE_CSHARP_STRUCT & 31));
        GenericTypeStyleMask[SCE_CSHARP_ENUM >> 5] |= (1U << (SCE_CSHARP_ENUM & 31));
        GenericTypeStyleMask[SCE_CSHARP_WORD2 >> 5] |= (1U << (SCE_CSHARP_WORD2 & 31));
        break;

    case NP2LEX_DART:
        CharacterPrefixMask['r' >> 5] |= (1 << ('r' & 31));
        RawStringStyleMask[SCE_DART_RAWSTRING_SQ >> 5] |= (1U << (SCE_DART_RAWSTRING_SQ & 31));
        RawStringStyleMask[SCE_DART_RAWSTRING_DQ >> 5] |= (1U << (SCE_DART_RAWSTRING_DQ & 31));
        RawStringStyleMask[SCE_DART_TRIPLE_RAWSTRING_SQ >> 5] |= (1U << (SCE_DART_TRIPLE_RAWSTRING_SQ & 31));
        RawStringStyleMask[SCE_DART_TRIPLE_RAWSTRING_DQ >> 5] |= (1U << (SCE_DART_TRIPLE_RAWSTRING_DQ & 31));
        GenericTypeStyleMask[SCE_DART_CLASS >> 5] |= (1U << (SCE_DART_CLASS & 31));
        GenericTypeStyleMask[SCE_DART_ENUM >> 5] |= (1U << (SCE_DART_ENUM & 31));
        GenericTypeStyleMask[SCE_DART_WORD2 >> 5] |= (1U << (SCE_DART_WORD2 & 31));
        break;

    case NP2LEX_DLANG:
        RawStringStyleMask[SCE_D_RAWSTRING >> 5] |= (1U << (SCE_D_RAWSTRING & 31));
        RawStringStyleMask[SCE_D_STRING_BT >> 5] |= (1U << (SCE_D_STRING_BT & 31));
        break;

    case NP2LEX_ELIXIR:
        RawStringStyleMask[SCE_ERLANG_VERBATIM_SIGIL >> 5] |= (1U << (SCE_ERLANG_VERBATIM_SIGIL & 31));
        RawStringStyleMask[SCE_ERLANG_TRIPLE_SIGIL_SQ >> 5] |= (1U << (SCE_ERLANG_TRIPLE_SIGIL_SQ & 31));
        RawStringStyleMask[SCE_ERLANG_TRIPLE_SIGIL_DQ >> 5] |= (1U << (SCE_ERLANG_TRIPLE_SIGIL_DQ & 31));
        break;

    case NP2LEX_ERLANG:
        RawStringStyleMask[SCE_ERLANG_TRIPLE_STRING_SQ >> 5] |= (1U << (SCE_ERLANG_TRIPLE_STRING_SQ & 31));
        RawStringStyleMask[SCE_ERLANG_TRIPLE_STRING_DQ >> 5] |= (1U << (SCE_ERLANG_TRIPLE_STRING_DQ & 31));
        RawStringStyleMask[SCE_ERLANG_VERBATIM_SIGIL >> 5] |= (1U << (SCE_ERLANG_VERBATIM_SIGIL & 31));
        RawStringStyleMask[SCE_ERLANG_TRIPLE_SIGIL_SQ >> 5] |= (1U << (SCE_ERLANG_TRIPLE_SIGIL_SQ & 31));
        RawStringStyleMask[SCE_ERLANG_TRIPLE_SIGIL_DQ >> 5] |= (1U << (SCE_ERLANG_TRIPLE_SIGIL_DQ & 31));
        break;

    case NP2LEX_FORTRAN:
        CharacterPrefixMask['B' >> 5] |= (1 << ('B' & 31));
        CharacterPrefixMask['O' >> 5] |= (1 << ('O' & 31));
        CharacterPrefixMask['Z' >> 5] |= (1 << ('Z' & 31));
        CharacterPrefixMask['b' >> 5] |= (1 << ('b' & 31));
        CharacterPrefixMask['o' >> 5] |= (1 << ('o' & 31));
        CharacterPrefixMask['z' >> 5] |= (1 << ('z' & 31));
        break;

    case NP2LEX_FSHARP:
        RawStringStyleMask[SCE_FSHARP_VERBATIM_STRING >> 5] |= (1U << (SCE_FSHARP_VERBATIM_STRING & 31));
        RawStringStyleMask[SCE_FSHARP_INTERPOLATED_VERBATIM_STRING >> 5] |=
            (1U << (SCE_FSHARP_INTERPOLATED_VERBATIM_STRING & 31));
        RawStringStyleMask[SCE_FSHARP_TRIPLE_STRING >> 5] |= (1U << (SCE_FSHARP_TRIPLE_STRING & 31));
        RawStringStyleMask[SCE_FSHARP_INTERPOLATED_TRIPLE_STRING >> 5] |=
            (1U << (SCE_FSHARP_INTERPOLATED_TRIPLE_STRING & 31));
        break;

    case NP2LEX_GO:
        RawStringStyleMask[SCE_GO_RAW_STRING >> 5] |= (1U << (SCE_GO_RAW_STRING & 31));
        break;

    case NP2LEX_GRADLE:
    case NP2LEX_GROOVY:
        GenericTypeStyleMask[SCE_GROOVY_CLASS >> 5] |= (1U << (SCE_GROOVY_CLASS & 31));
        GenericTypeStyleMask[SCE_GROOVY_INTERFACE >> 5] |= (1U << (SCE_GROOVY_INTERFACE & 31));
        GenericTypeStyleMask[SCE_GROOVY_TRAIT >> 5] |= (1U << (SCE_GROOVY_TRAIT & 31));
        GenericTypeStyleMask[SCE_GROOVY_ENUM >> 5] |= (1U << (SCE_GROOVY_ENUM & 31));
        break;

    case NP2LEX_HAXE:
        GenericTypeStyleMask[SCE_HAXE_CLASS >> 5] |= (1U << (SCE_HAXE_CLASS & 31));
        GenericTypeStyleMask[SCE_HAXE_INTERFACE >> 5] |= (1U << (SCE_HAXE_INTERFACE & 31));
        GenericTypeStyleMask[SCE_HAXE_ENUM >> 5] |= (1U << (SCE_HAXE_ENUM & 31));
        break;

    case NP2LEX_HTML:
    case NP2LEX_XML:
        CommentStyleMask[SCE_H_COMMENT >> 5] |= (1U << (SCE_H_COMMENT & 31));
        CommentStyleMask[SCE_H_XCCOMMENT >> 5] |= (1U << (SCE_H_XCCOMMENT & 31));
        CommentStyleMask[SCE_H_SGML_COMMENT >> 5] |= (1U << (SCE_H_SGML_COMMENT & 31));
        CommentStyleMask[SCE_H_SGML_1ST_PARAM_COMMENT >> 5] |= (1U << (SCE_H_SGML_1ST_PARAM_COMMENT & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTLINE) >> 5] |= (1U << (js_style(SCE_JS_COMMENTLINE) & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTBLOCK) >> 5] |= (1U << (js_style(SCE_JS_COMMENTBLOCK) & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTBLOCKDOC) >> 5] |= (1U << (js_style(SCE_JS_COMMENTBLOCKDOC) & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTTAGAT) >> 5] |= (1U << (js_style(SCE_JS_COMMENTTAGAT) & 31));
        CommentStyleMask[js_style(SCE_JS_TASKMARKER) >> 5] |= (1U << (js_style(SCE_JS_TASKMARKER) & 31));
        CommentStyleMask[css_style(SCE_CSS_COMMENTBLOCK) >> 5] |= (1U << (css_style(SCE_CSS_COMMENTBLOCK) & 31));
        CommentStyleMask[css_style(SCE_CSS_CDO_CDC) >> 5] |= (1U << (css_style(SCE_CSS_CDO_CDC) & 31));
        CommentStyleMask[SCE_HB_COMMENTLINE >> 5] |= (1U << (SCE_HB_COMMENTLINE & 31));
        break;

    case NP2LEX_JAVA:
        GenericTypeStyleMask[SCE_JAVA_CLASS >> 5] |= (1U << (SCE_JAVA_CLASS & 31));
        GenericTypeStyleMask[SCE_JAVA_INTERFACE >> 5] |= (1U << (SCE_JAVA_INTERFACE & 31));
        GenericTypeStyleMask[SCE_JAVA_ENUM >> 5] |= (1U << (SCE_JAVA_ENUM & 31));
        break;

    case NP2LEX_JULIA:
        RawStringStyleMask[SCE_JULIA_RAWSTRING >> 5] |= (1U << (SCE_JULIA_RAWSTRING & 31));
        RawStringStyleMask[SCE_JULIA_TRIPLE_RAWSTRING >> 5] |= (1U << (SCE_JULIA_TRIPLE_RAWSTRING & 31));
        break;

    case NP2LEX_KOTLIN:
        RawStringStyleMask[SCE_KOTLIN_RAWSTRING >> 5] |= (1U << (SCE_KOTLIN_RAWSTRING & 31));
        GenericTypeStyleMask[SCE_KOTLIN_CLASS >> 5] |= (1U << (SCE_KOTLIN_CLASS & 31));
        GenericTypeStyleMask[SCE_KOTLIN_INTERFACE >> 5] |= (1U << (SCE_KOTLIN_INTERFACE & 31));
        GenericTypeStyleMask[SCE_KOTLIN_ENUM >> 5] |= (1U << (SCE_KOTLIN_ENUM & 31));
        break;

    case NP2LEX_LUA:
        RawStringStyleMask[SCE_LUA_LITERALSTRING >> 5] |= (1U << (SCE_LUA_LITERALSTRING & 31));
        break;

    case NP2LEX_MARKDOWN:
        CommentStyleMask[SCE_H_COMMENT >> 5] |= (1U << (SCE_H_COMMENT & 31));
        CommentStyleMask[SCE_H_SGML_COMMENT >> 5] |= (1U << (SCE_H_SGML_COMMENT & 31));
        CommentStyleMask[STYLE_COMMENT_LINK >> 5] |= (1U << (STYLE_COMMENT_LINK & 31));
        break;

    case NP2LEX_NIM:
        RawStringStyleMask[SCE_NIM_RAWSTRING >> 5] |= (1U << (SCE_NIM_RAWSTRING & 31));
        RawStringStyleMask[SCE_NIM_RAWFMTSTRING >> 5] |= (1U << (SCE_NIM_RAWFMTSTRING & 31));
        RawStringStyleMask[SCE_NIM_TRIPLE_STRING >> 5] |= (1U << (SCE_NIM_TRIPLE_STRING & 31));
        RawStringStyleMask[SCE_NIM_TRIPLE_FMTSTRING >> 5] |= (1U << (SCE_NIM_TRIPLE_FMTSTRING & 31));
        break;

    case NP2LEX_OCAML:
        RawStringStyleMask[SCE_OCAML_QUOTED_STRING >> 5] |= (1U << (SCE_OCAML_QUOTED_STRING & 31));
        break;

    case NP2LEX_PERL:
        RawStringStyleMask[SCE_PL_STRING_SQ >> 5] |= (1U << (SCE_PL_STRING_SQ & 31));
        break;

    case NP2LEX_PHP:
        RawStringStyleMask[SCE_PHP_STRING_SQ >> 5] |= (1U << (SCE_PHP_STRING_SQ & 31));
        RawStringStyleMask[SCE_PHP_NOWDOC >> 5] |= (1U << (SCE_PHP_NOWDOC & 31));
        CommentStyleMask[SCE_H_COMMENT >> 5] |= (1U << (SCE_H_COMMENT & 31));
        CommentStyleMask[SCE_H_SGML_COMMENT >> 5] |= (1U << (SCE_H_SGML_COMMENT & 31));
        CommentStyleMask[SCE_PHP_COMMENTLINE >> 5] |= (1U << (SCE_PHP_COMMENTLINE & 31));
        CommentStyleMask[SCE_PHP_COMMENTBLOCK >> 5] |= (1U << (SCE_PHP_COMMENTBLOCK & 31));
        CommentStyleMask[SCE_PHP_COMMENTBLOCKDOC >> 5] |= (1U << (SCE_PHP_COMMENTBLOCKDOC & 31));
        CommentStyleMask[SCE_PHP_COMMENTTAGAT >> 5] |= (1U << (SCE_PHP_COMMENTTAGAT & 31));
        CommentStyleMask[SCE_PHP_TASKMARKER >> 5] |= (1U << (SCE_PHP_TASKMARKER & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTLINE) >> 5] |= (1U << (js_style(SCE_JS_COMMENTLINE) & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTBLOCK) >> 5] |= (1U << (js_style(SCE_JS_COMMENTBLOCK) & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTBLOCKDOC) >> 5] |= (1U << (js_style(SCE_JS_COMMENTBLOCKDOC) & 31));
        CommentStyleMask[js_style(SCE_JS_COMMENTTAGAT) >> 5] |= (1U << (js_style(SCE_JS_COMMENTTAGAT) & 31));
        CommentStyleMask[js_style(SCE_JS_TASKMARKER) >> 5] |= (1U << (js_style(SCE_JS_TASKMARKER) & 31));
        CommentStyleMask[css_style(SCE_CSS_COMMENTBLOCK) >> 5] |= (1U << (css_style(SCE_CSS_COMMENTBLOCK) & 31));
        CommentStyleMask[css_style(SCE_CSS_CDO_CDC) >> 5] |= (1U << (css_style(SCE_CSS_CDO_CDC) & 31));
        break;

    case NP2LEX_POWERSHELL:
        RawStringStyleMask[SCE_POWERSHELL_STRING_SQ >> 5] |= (1U << (SCE_POWERSHELL_STRING_SQ & 31));
        RawStringStyleMask[SCE_POWERSHELL_HERE_STRING_SQ >> 5] |= (1U << (SCE_POWERSHELL_HERE_STRING_SQ & 31));
        break;

    case NP2LEX_PYTHON:
        CharacterPrefixMask['B' >> 5] |= (1 << ('B' & 31));
        CharacterPrefixMask['F' >> 5] |= (1 << ('F' & 31));
        CharacterPrefixMask['R' >> 5] |= (1 << ('R' & 31));
        CharacterPrefixMask['T' >> 5] |= (1 << ('T' & 31));
        CharacterPrefixMask['U' >> 5] |= (1 << ('U' & 31));
        CharacterPrefixMask['b' >> 5] |= (1 << ('b' & 31));
        CharacterPrefixMask['f' >> 5] |= (1 << ('f' & 31));
        CharacterPrefixMask['r' >> 5] |= (1 << ('r' & 31));
        CharacterPrefixMask['t' >> 5] |= (1 << ('t' & 31));
        CharacterPrefixMask['u' >> 5] |= (1 << ('u' & 31));
        RawStringStyleMask[SCE_PY_RAWSTRING_SQ >> 5] |= (1U << (SCE_PY_RAWSTRING_SQ & 31));
        RawStringStyleMask[SCE_PY_RAWSTRING_DQ >> 5] |= (1U << (SCE_PY_RAWSTRING_DQ & 31));
        RawStringStyleMask[SCE_PY_TRIPLE_RAWSTRING_SQ >> 5] |= (1U << (SCE_PY_TRIPLE_RAWSTRING_SQ & 31));
        RawStringStyleMask[SCE_PY_TRIPLE_RAWSTRING_DQ >> 5] |= (1U << (SCE_PY_TRIPLE_RAWSTRING_DQ & 31));
        RawStringStyleMask[SCE_PY_RAWFMTSTRING_SQ >> 5] |= (1U << (SCE_PY_RAWFMTSTRING_SQ & 31));
        RawStringStyleMask[SCE_PY_RAWFMTSTRING_DQ >> 5] |= (1U << (SCE_PY_RAWFMTSTRING_DQ & 31));
        RawStringStyleMask[SCE_PY_TRIPLE_RAWFMTSTRING_SQ >> 5] |= (1U << (SCE_PY_TRIPLE_RAWFMTSTRING_SQ & 31));
        RawStringStyleMask[SCE_PY_TRIPLE_RAWFMTSTRING_DQ >> 5] |= (1U << (SCE_PY_TRIPLE_RAWFMTSTRING_DQ & 31));
        RawStringStyleMask[SCE_PY_RAWBYTES_SQ >> 5] |= (1U << (SCE_PY_RAWBYTES_SQ & 31));
        RawStringStyleMask[SCE_PY_RAWBYTES_DQ >> 5] |= (1U << (SCE_PY_RAWBYTES_DQ & 31));
        RawStringStyleMask[SCE_PY_TRIPLE_RAWBYTES_SQ >> 5] |= (1U << (SCE_PY_TRIPLE_RAWBYTES_SQ & 31));
        RawStringStyleMask[SCE_PY_TRIPLE_RAWBYTES_DQ >> 5] |= (1U << (SCE_PY_TRIPLE_RAWBYTES_DQ & 31));
        break;

    case NP2LEX_RESOURCESCRIPT:
        CharacterPrefixMask['L' >> 5] |= (1 << ('L' & 31));
        CharacterPrefixMask['U' >> 5] |= (1 << ('U' & 31));
        CharacterPrefixMask['u' >> 5] |= (1 << ('u' & 31));
        RawStringStyleMask[SCE_C_STRINGRAW >> 5] |= (1U << (SCE_C_STRINGRAW & 31));
        RawStringStyleMask[SCE_C_COMMENTDOC_TAG >> 5] |= (1U << (SCE_C_COMMENTDOC_TAG & 31));
        break;

    case NP2LEX_RLANG:
        CharacterPrefixMask['R' >> 5] |= (1 << ('R' & 31));
        CharacterPrefixMask['r' >> 5] |= (1 << ('r' & 31));
        RawStringStyleMask[SCE_R_RAWSTRING_SQ >> 5] |= (1U << (SCE_R_RAWSTRING_SQ & 31));
        RawStringStyleMask[SCE_R_RAWSTRING_DQ >> 5] |= (1U << (SCE_R_RAWSTRING_DQ & 31));
        break;

    case NP2LEX_RUBY:
        RawStringStyleMask[SCE_RB_STRING_SQ >> 5] |= (1U << (SCE_RB_STRING_SQ & 31));
        break;

    case NP2LEX_RUST:
        CharacterPrefixMask['b' >> 5] |= (1 << ('b' & 31));
        RawStringStyleMask[SCE_RUST_RAW_STRING >> 5] |= (1U << (SCE_RUST_RAW_STRING & 31));
        RawStringStyleMask[SCE_RUST_RAW_BYTESTRING >> 5] |= (1U << (SCE_RUST_RAW_BYTESTRING & 31));
        GenericTypeStyleMask[SCE_RUST_TYPE >> 5] |= (1U << (SCE_RUST_TYPE & 31));
        GenericTypeStyleMask[SCE_RUST_STRUCT >> 5] |= (1U << (SCE_RUST_STRUCT & 31));
        GenericTypeStyleMask[SCE_RUST_TRAIT >> 5] |= (1U << (SCE_RUST_TRAIT & 31));
        GenericTypeStyleMask[SCE_RUST_ENUMERATION >> 5] |= (1U << (SCE_RUST_ENUMERATION & 31));
        GenericTypeStyleMask[SCE_RUST_UNION >> 5] |= (1U << (SCE_RUST_UNION & 31));
        break;

    case NP2LEX_SQL:
        CharacterPrefixMask['B' >> 5] |= (1 << ('B' & 31));
        CharacterPrefixMask['Q' >> 5] |= (1 << ('Q' & 31));
        CharacterPrefixMask['X' >> 5] |= (1 << ('X' & 31));
        CharacterPrefixMask['b' >> 5] |= (1 << ('b' & 31));
        CharacterPrefixMask['q' >> 5] |= (1 << ('q' & 31));
        CharacterPrefixMask['x' >> 5] |= (1 << ('x' & 31));
        RawStringStyleMask[SCE_SQL_QOPERATOR >> 5] |= (1U << (SCE_SQL_QOPERATOR & 31));
        break;

    case NP2LEX_SWIFT:
        RawStringStyleMask[SCE_SWIFT_STRING_ED >> 5] |= (1U << (SCE_SWIFT_STRING_ED & 31));
        RawStringStyleMask[SCE_SWIFT_TRIPLE_STRING_ED >> 5] |= (1U << (SCE_SWIFT_TRIPLE_STRING_ED & 31));
        GenericTypeStyleMask[SCE_SWIFT_CLASS >> 5] |= (1U << (SCE_SWIFT_CLASS & 31));
        GenericTypeStyleMask[SCE_SWIFT_STRUCT >> 5] |= (1U << (SCE_SWIFT_STRUCT & 31));
        GenericTypeStyleMask[SCE_SWIFT_PROTOCOL >> 5] |= (1U << (SCE_SWIFT_PROTOCOL & 31));
        GenericTypeStyleMask[SCE_SWIFT_ENUM >> 5] |= (1U << (SCE_SWIFT_ENUM & 31));
        break;

    case NP2LEX_VHDL:
        RawStringStyleMask[SCE_VHDL_STRING >> 5] |= (1U << (SCE_VHDL_STRING & 31));
        break;

    // NOLINTNEXTLINE(bugprone-branch-clone): distinct lexer style constants currently have the same value.
    case NP2LEX_VIM:
        RawStringStyleMask[SCE_VIM_STRING_SQ >> 5] |= (1U << (SCE_VIM_STRING_SQ & 31));
        break;

    case NP2LEX_ZIG:
        RawStringStyleMask[SCE_ZIG_MULTISTRING >> 5] |= (1U << (SCE_ZIG_MULTISTRING & 31));
        break;

    default:
        break;
    }

    for (unsigned style = 1; style <= pLex->commentStyleMarker && style < 256; ++style)
    {
        CommentStyleMask[style >> 5] |= 1U << (style & 31);
    }
}
const EditStyleMasks& GetEditStyleMasks(const LanguageDefinition& lexer)
{
    struct Entry
    {
        uint64_t version = 0;
        EditStyleMasks cache;
    };
    static std::map<std::string, Entry> caches;
    auto& entry = caches[lexer.id];
    if (entry.version != lexer.rulesVersion || entry.cache.owner.get() != &lexer)
    {
        entry.cache = {};
        entry.cache.Initialize(&lexer);
        entry.cache.owner = lexer.shared_from_this();
        entry.version = lexer.rulesVersion;
    }
    return entry.cache;
}
