// Lightweight presentation of code in LSP popups. No lexer or document is created.
// shortcut: language-neutral tokens; use the document lexer if language-specific colouring becomes necessary.
// Distributed under the Scintilla License.txt.
#pragma once

namespace Scintilla::Internal::PopupText {

enum class Kind { Plain, Type, Keyword, Function, Number, String, Comment };
struct Token { size_t length; Kind kind; };

constexpr bool Word(unsigned char c) noexcept {
	return c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

inline Token Next(std::string_view text) noexcept {
	if (text.empty()) return {0, Kind::Plain};
	size_t end = 1;
	const char first = text.front();
	if (text.starts_with("//")) return {text.size(), Kind::Comment};
	if (first == '\"' || first == '\'') {
		while (end < text.size()) {
			if (text[end] == '\\' && end + 1 < text.size()) end += 2;
			else if (text[end++] == first) break;
		}
		return {end, Kind::String};
	}
	if (!Word(static_cast<unsigned char>(first))) return {1, Kind::Plain};
	while (end < text.size() && Word(static_cast<unsigned char>(text[end]))) ++end;
	if (first >= '0' && first <= '9') return {end, Kind::Number};
	const auto word = text.substr(0, end);
	constexpr std::string_view keywords = " const constexpr consteval static inline virtual override final noexcept public private protected class struct enum template typename auto return void bool char short int long float double unsigned signed null nullptr true false def fn let var function async await import from " ;
	for (auto at = keywords.find(word); at != std::string_view::npos; at = keywords.find(word, at + 1)) {
		if (at > 0 && keywords[at - 1] == ' ' && keywords[at + word.size()] == ' ')
			return {end, Kind::Keyword};
	}
	const auto next = text.find_first_not_of(" \t", end);
	if (next != std::string_view::npos && text[next] == '(') return {end, Kind::Function};
	return {end, Kind::Type};
}

inline ColourRGBA Ink(Kind kind, ColourRGBA plain, ColourRGBA back) noexcept {
	const bool dark = back.GetRed() + back.GetGreen() + back.GetBlue() < 384;
	switch (kind) {
	case Kind::Type: return dark ? ColourRGBA(110, 190, 240) : ColourRGBA(0, 115, 175);
	case Kind::Keyword: return dark ? ColourRGBA(215, 150, 235) : ColourRGBA(160, 55, 180);
	case Kind::Function: return dark ? ColourRGBA(170, 180, 255) : ColourRGBA(80, 95, 220);
	case Kind::Number: return dark ? ColourRGBA(240, 185, 120) : ColourRGBA(170, 85, 0);
	case Kind::String: return dark ? ColourRGBA(160, 210, 145) : ColourRGBA(45, 125, 65);
	case Kind::Comment: return plain.MixedWith(back);
	default: return plain;
	}
}

}
