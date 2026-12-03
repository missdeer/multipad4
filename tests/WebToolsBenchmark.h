#pragma once
#include "WebToolsPluginTests.h"
#include "EditTransformTests.h"
#include "../plugins/PluginApi.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>
#include <psapi.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace webtoolsbench {

struct ReadSample {
    double ms = 0.0;
    double cpuMs = 0.0;
    SIZE_T privateBefore = 0;
    SIZE_T peakPrivate = 0;
    uint64_t textHash = 0;
    uint64_t styleHash = 0;
};

struct FormatSample {
    double callbackMs = 0.0;
    double cpuMs = 0.0;
    SIZE_T privateBefore = 0;
    SIZE_T peakPrivate = 0;
    size_t outputSize = 0;
    uint64_t textHash = 0;
    uint64_t styleHash = 0;
    uint64_t undoneHash = 0;
};

enum class ReadMode { ProxyLegacy, ProxyInterleaved, NativeNonInterleaved };

enum class FormatStrategy {
    BaselineProxy,
    NativeVecNoReserve,
    NativeOverwriteNoReserve,
    NativeReserveLength,
    NativeReservePretty15x,
};

inline ReadSample MeasureRead(MainFrame& frame, EditorDocument& doc, ReadMode mode, bool sampleMemory) {
    using Clock = std::chrono::steady_clock;
    const auto length = static_cast<size_t>(doc.Send(SCI_GETLENGTH));
    doc.Send(SCI_COLOURISE, 0, static_cast<LPARAM>(length));

    ReadSample sample;
    sample.privateBefore = transformtest::PrivateBytes();
    std::atomic<SIZE_T> peak{sample.privateBefore};
    std::optional<std::jthread> sampler;
    if (sampleMemory) {
        sampler.emplace([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                PROCESS_MEMORY_COUNTERS_EX memory{};
                memory.cb = sizeof(memory);
                if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                         sizeof(memory))) {
                    peak.store((std::max)(peak.load(), memory.PrivateUsage));
                }
                Sleep(1);
            }
        });
    }

    const auto cpuStart = transformtest::CpuMilliseconds();
    const auto start = Clock::now();

    std::string_view textView;
    std::string_view styleView;
    std::vector<char> buf;
    std::string styleTmp;
    std::unique_ptr<char[]> overwriteBuf;

    if (mode == ReadMode::ProxyLegacy) {
        HWND proxy = frame.plugins.proxy;
        buf.assign(length * 2 + 2, '\0');
        char* text = buf.data() + length + 1;
        Sci_TextRangeFull range{{0, static_cast<Sci_Position>(length)}, text};
        SendMessageW(proxy, SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
        const auto direct = reinterpret_cast<SciFnDirect>(SendMessageW(proxy, SCI_GETDIRECTFUNCTION, 0, 0));
        const auto pointer = SendMessageW(proxy, SCI_GETDIRECTPOINTER, 0, 0);
        for (size_t i = 0; i < length; ++i) {
            buf[i] = static_cast<char>(direct(pointer, SCI_GETSTYLEINDEXAT, i, 0));
        }
        styleView = {buf.data(), length};
        textView = {text, length};
    } else if (mode == ReadMode::ProxyInterleaved) {
        HWND proxy = frame.plugins.proxy;
        buf.assign(length * 2 + 2, '\0');
        Sci_TextRangeFull range{{0, static_cast<Sci_Position>(length)}, buf.data()};
        const auto read = SendMessageW(proxy, SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range));
        if (read != static_cast<LRESULT>(length * 2))
            throw std::runtime_error("Proxy SCI_GETSTYLEDTEXTFULL count mismatch in benchmark.");
        styleTmp.resize(length * 2);
        for (size_t i = 0; i < length; ++i) {
            styleTmp[i] = buf[2 * i + 1];
            styleTmp[length + i] = buf[2 * i];
        }
        styleView = {styleTmp.data(), length};
        textView = {styleTmp.data() + length, length};
    } else {
        const auto nativeEditor = reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETEDITORWINDOW, 0, 0));
        const auto direct = reinterpret_cast<SciFnDirect>(SendMessageW(nativeEditor, SCI_GETDIRECTFUNCTION, 0, 0));
        const auto pointer = direct ? SendMessageW(nativeEditor, SCI_GETDIRECTPOINTER, 0, 0) : 0;
        overwriteBuf = std::make_unique_for_overwrite<char[]>(length * 2 + 2);
        Sci_TextRangeFull range{{0, static_cast<Sci_Position>(length)}, overwriteBuf.get()};
        const auto read = (direct && pointer)
                              ? direct(pointer, SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range))
                              : SendMessageW(nativeEditor, SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range));
        if (read != static_cast<LRESULT>(length))
            throw std::runtime_error("Native SCI_GETSTYLEDTEXTFULL count mismatch in benchmark.");
        styleView = {overwriteBuf.get(), length};
        textView = {overwriteBuf.get() + length + 1, length};
    }

    sample.ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    sample.cpuMs = transformtest::CpuMilliseconds() - cpuStart;
    if (sampler) {
        sampler->request_stop();
        sampler->join();
    }
    sample.peakPrivate = peak.load();
    sample.textHash = webtoolstest::Fnv1a64(textView);
    sample.styleHash = webtoolstest::Fnv1a64(styleView);
    return sample;
}

namespace format_kernel {
constexpr uint32_t DefaultWordCharSet[8] = {0x00000000U, 0x03ff0000U, 0x87fffffeU, 0x07fffffeU,
                                            0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU};
inline bool BitTestEx(const uint32_t* values, unsigned value) {
    return value < 256 && (values[value >> 5] & (1U << (value & 31)));
}
enum {
    SpaceOption_None = 0,
    SpaceOption_IndentAfter = 1,
    SpaceOption_SpaceBefore = 2,
    SpaceOption_SpaceAfter = 4,
    SpaceOption_NewLineBefore = 8,
    SpaceOption_NewLineAfter = 16,
    SpaceOption_DanglingStmt = 32,
    SpaceOption_PushBrace = 64,
    SpaceOption_PopBrace = 128,
};
inline int AddStyleSeparator(const MultiPadLexerMetadata* pLex, int ch, int chPrev, unsigned style) noexcept {
    if ((style >= pLex->stringStyleFirst && style <= pLex->stringStyleLast) ||
        (pLex->iLexer == SCLEX_JSON && (style == SCE_JSON_PROPERTYNAME)) ||
        (pLex->iLexer == SCLEX_JAVASCRIPT && (style == SCE_JS_KEY || style == SCE_JS_OPERATOR_PF))) {
        return SpaceOption_None;
    }
    if (ch == '+' || ch == '-') {
        if (style == SCE_CSS_OPERATOR2 && pLex->iLexer == SCLEX_CSS) {
            return SpaceOption_SpaceBefore | SpaceOption_SpaceAfter;
        }
        if (ch == chPrev) {
            return SpaceOption_SpaceBefore;
        }
    }
    if (BitTestEx(DefaultWordCharSet, chPrev)) {
        if (BitTestEx(DefaultWordCharSet, ch) || (ch == '-' && pLex->iLexer == SCLEX_CSS)) {
            return SpaceOption_SpaceBefore;
        }
        if ((ch == '.' || ch == '$' || ch == '#') && style != pLex->operatorStyle && style != pLex->operatorStyle2) {
            return SpaceOption_SpaceBefore;
        }
    }
    return SpaceOption_None;
}
inline void CodePretty(std::string& output, const MultiPadLexerMetadata* pLex, const char* styledText, size_t textLength,
                       unsigned eolMode, bool useTabs, unsigned tabWidth) {
    char fmtbuf[128];
    std::string braceStack(1, '\0');
    memset(fmtbuf, 0, 4);
    unsigned fmtlen = 0;
    uint32_t blockLevel = 0;
    uint32_t indentPrev = 0;
    uint8_t chPrev = 0;
    uint8_t chPrevNonWhite = 0;
    bool commentEndEOL = false;
    bool defaultCase = false;
    unsigned eol = '\r' | ('\n' << 8);
    unsigned eolWidth = eolMode;
    eol >>= 8 * (eolWidth >> 1);
    eolWidth = (eolWidth == SC_EOL_CRLF) ? 2 : 1;
    constexpr unsigned maxFmtLen = sizeof(fmtbuf) - 4 - 4;
    constexpr uint8_t braceObject = '{' + 1;
    constexpr uint8_t braceTemplate = '{' + 2;
    constexpr uint8_t bracketArray = '[' + 1;
    uint8_t braceTop = '\0';
    uint8_t stylePrev = styledText[0];
    uint8_t styleBefore = stylePrev;
    const char* const textBuffer = styledText + textLength + 1;
    for (size_t offset = 0; offset < textLength; offset++) {
        if (fmtlen >= maxFmtLen) {
            output += std::string_view{fmtbuf, fmtlen - 4};
            memcpy(fmtbuf, &fmtbuf[fmtlen - 4], 4);
            fmtlen = 4;
        }
        const uint8_t style = styledText[offset];
        if (style == 0) {
            styleBefore = 0;
            continue;
        }
        int spaceOption = SpaceOption_None;
        unsigned operatorLen = 0;
        const uint8_t ch = textBuffer[offset];
        if (style <= pLex->commentStyleMarker) {
            if (ch == '/' && (chPrev == '\n' || styleBefore == 0 || styleBefore > pLex->commentStyleMarker) &&
                textBuffer[offset + 1] == '/') {
                commentEndEOL = true;
            } else if (styledText[offset + 1] == 0 &&
                       (textBuffer[offset + 1] == '\n' || textBuffer[offset + 1] == '\r')) {
                commentEndEOL = true;
                spaceOption = SpaceOption_NewLineAfter;
            }
        } else if (style != styleBefore) {
            spaceOption = AddStyleSeparator(pLex, ch, chPrev, style);
            if (style == SCE_JS_WORD && pLex->iLexer == SCLEX_JAVASCRIPT && (ch == 'c' || ch == 'd')) {
                if ((textBuffer[offset + 1] == 'a' || textBuffer[offset + 1] == 'e') &&
                    (textBuffer[offset + 2] == 's' || textBuffer[offset + 2] == 'f')) {
                    defaultCase = true;
                    spaceOption |= SpaceOption_NewLineBefore;
                }
            }
            if (chPrev == ')') {
                if (pLex->iLexer != SCLEX_JSON &&
                    (stylePrev == pLex->operatorStyle || stylePrev == pLex->operatorStyle2)) {
                    if (pLex->iLexer == SCLEX_CSS) {
                        if ((ch == '+' || ch == '-') || (ch != ':' && style != SCE_CSS_OPERATOR)) {
                            spaceOption |= SpaceOption_SpaceBefore;
                        }
                    } else if (style != SCE_JS_OPERATOR && style != SCE_JS_OPERATOR2) {
                        spaceOption |= SpaceOption_NewLineBefore | SpaceOption_DanglingStmt;
                        indentPrev++;
                    }
                }
            } else if ((stylePrev == SCE_CSS_AT_RULE && pLex->iLexer == SCLEX_CSS) ||
                       (stylePrev == SCE_JS_WORD && pLex->iLexer == SCLEX_JAVASCRIPT &&
                        (style <= SCE_JS_OPERATOR_PF || ch == '{' || ch == '[' || ch == '!' || ch == '~' ||
                         (ch == '(' && chPrev != 't')))) {
                spaceOption |= SpaceOption_SpaceBefore;
            }
        }
        if (style == pLex->operatorStyle || style == pLex->operatorStyle2) {
            if (ch == ':') {
                spaceOption |= SpaceOption_SpaceAfter;
                if (pLex->iLexer == SCLEX_JAVASCRIPT) {
                    if (defaultCase && braceTop == '{') {
                        defaultCase = false;
                        spaceOption |= SpaceOption_NewLineAfter;
                    } else if (stylePrev != SCE_JS_KEY && stylePrev != SCE_JS_LABEL &&
                               (stylePrev != SCE_JS_WORD || chPrev != 't')) {
                        spaceOption |= SpaceOption_SpaceBefore;
                    }
                }
            } else if (ch == ',') {
                if (pLex->iLexer == SCLEX_JSON || braceTop == braceObject || braceTop == bracketArray) {
                    spaceOption |= SpaceOption_NewLineAfter;
                } else {
                    spaceOption |= SpaceOption_SpaceAfter;
                }
            } else if (ch == ';') {
                if (braceTop == '(') {
                    spaceOption |= SpaceOption_SpaceAfter;
                } else {
                    spaceOption |= SpaceOption_NewLineAfter;
                }
            } else if (ch == '{' || ch == '[') {
                if (ch == '{' && (chPrev == ')' || pLex->iLexer == SCLEX_CSS)) {
                    spaceOption |= SpaceOption_SpaceBefore;
                }
                if (pLex->iLexer == SCLEX_JAVASCRIPT) {
                    spaceOption |= SpaceOption_PushBrace;
                    if (chPrev == '$' && style == styleBefore) {
                        braceTop = braceTemplate;
                    } else if (chPrevNonWhite == '=' || chPrevNonWhite == '(' || chPrevNonWhite == ',' ||
                               chPrevNonWhite == '[' ||
                               (chPrevNonWhite == ':' && (braceTop == braceObject || braceTop == bracketArray))) {
                        braceTop = ch + 1;
                        spaceOption |= SpaceOption_NewLineAfter | SpaceOption_IndentAfter;
                    } else {
                        braceTop = ch;
                        if (ch == '{') {
                            spaceOption |= SpaceOption_NewLineAfter | SpaceOption_IndentAfter;
                            if (stylePrev >= SCE_JS_IDENTIFIER) {
                                spaceOption |= SpaceOption_SpaceBefore;
                            }
                        }
                    }
                } else if (ch == '{' || pLex->iLexer == SCLEX_JSON) {
                    spaceOption |= SpaceOption_NewLineAfter | SpaceOption_IndentAfter;
                }
            } else if (ch == '}' || ch == ']') {
                if ((ch == '}' && braceTop != braceTemplate) ||
                    (ch == ']' && (braceTop == bracketArray || pLex->iLexer == SCLEX_JSON))) {
                    spaceOption |= SpaceOption_NewLineBefore | SpaceOption_NewLineAfter;
                    if (blockLevel > 0) {
                        --blockLevel;
                    }
                }
                if (pLex->iLexer == SCLEX_JAVASCRIPT && static_cast<uint8_t>(ch - braceTop) < 3) {
                    spaceOption |= SpaceOption_PopBrace;
                }
            } else if (pLex->iLexer != SCLEX_JSON) {
                if (pLex->iLexer == SCLEX_CSS) {
                    const uint8_t chNext = textBuffer[offset + 1];
                    if (style == SCE_CSS_OPERATOR2 || ch == '>' ||
                        (ch == '&' && chNext != ':' && chNext != '.' && chNext != ')') ||
                        (ch == '~' && chNext != '=') || (ch == '|' && chNext == '|') ||
                        (ch == '+' && styledText[offset + 1] != SCE_CSS_NUMBER &&
                         styledText[offset + 1] != SCE_CSS_DIMENSION)) {
                        spaceOption |= SpaceOption_SpaceAfter;
                        if (ch == '|') {
                            operatorLen = 2;
                        }
                        if (chPrev != '(') {
                            spaceOption |= SpaceOption_SpaceBefore;
                        }
                    } else if (ch == '!') {
                        spaceOption |= SpaceOption_SpaceBefore;
                    }
                } else {
                    if (ch == '(') {
                        braceTop = '(';
                        spaceOption |= SpaceOption_PushBrace;
                    } else if (ch == ')') {
                        if (braceTop == '(') {
                            spaceOption |= SpaceOption_PopBrace;
                        }
                    } else if (ch != '.' && ch != '~' && ch != '$') {
                        uint8_t chNext = textBuffer[offset + 1];
                        if (chNext == '=' || (ch != '!' && ch == chNext)) {
                            operatorLen = 2;
                            spaceOption |= SpaceOption_SpaceBefore | SpaceOption_SpaceAfter;
                            chNext = textBuffer[offset + 2];
                            if (chNext == '=' || chNext == '>') {
                                operatorLen = 3;
                                if (chNext == '>' && textBuffer[offset + 3] == '=') {
                                    operatorLen = 4;
                                }
                            }
                        } else if (ch == '+' || ch == '-') {
                            if (stylePrev == SCE_JS_WORD) {
                                spaceOption |= SpaceOption_SpaceBefore;
                            } else if (chPrevNonWhite == ')' || chPrevNonWhite == ']' ||
                                       (stylePrev >= SCE_JS_NUMBER && stylePrev <= SCE_JS_OPERATOR_PF) ||
                                       (stylePrev >= SCE_JS_IDENTIFIER && stylePrev <= SCE_JS_CONSTANT)) {
                                spaceOption |= SpaceOption_SpaceBefore | SpaceOption_SpaceAfter;
                            }
                        } else if (ch == '*' && stylePrev == SCE_JS_WORD) {
                            spaceOption |= SpaceOption_SpaceAfter;
                        } else if (ch != '!' && (ch != '?' || chNext != '.')) {
                            spaceOption |= SpaceOption_SpaceBefore | SpaceOption_SpaceAfter;
                            if (ch == '=' && chNext == '>') {
                                operatorLen = 2;
                            }
                        }
                    }
                }
            }
            if (chPrev == '\n' &&
                (ch == ',' || ch == ')' || ch == ';' || ch == '=' || ch == ':' ||
                 (ch == '.' && pLex->iLexer != SCLEX_CSS) ||
                 ((ch == ']' || ch == '}') && chPrevNonWhite == ch - 2))) {
                chPrev = '\0';
                fmtlen -= eolWidth;
                if ((spaceOption & SpaceOption_NewLineBefore) == 0) {
                    chPrev = fmtbuf[fmtlen - 1];
                }
            }
            if (spaceOption & SpaceOption_PushBrace) {
                braceStack.push_back(static_cast<char>(braceTop));
            } else if (spaceOption & SpaceOption_PopBrace) {
                braceStack.pop_back();
                braceTop = braceStack.back();
            }
        }
        if (chPrev > ' ') {
            if (spaceOption & SpaceOption_NewLineBefore) {
                chPrev = '\n';
                memcpy(&fmtbuf[fmtlen], &eol, 2);
                fmtlen += eolWidth;
            } else if (spaceOption & SpaceOption_SpaceBefore) {
                fmtbuf[fmtlen++] = ' ';
            }
        }
        if (chPrev == '\n') {
            uint32_t count = (spaceOption & SpaceOption_DanglingStmt) ? indentPrev : blockLevel;
            indentPrev = count;
            char indent = '\t';
            if (!useTabs) {
                indent = ' ';
                count *= tabWidth;
            }
            if (count != 0) {
                output += std::string_view{fmtbuf, fmtlen};
                fmtlen = 0;
                output.append(count, indent);
            }
        }
        if (ch == '\r' || ch == '\n') {
            spaceOption |= SpaceOption_NewLineAfter;
            if (ch == '\r' && textBuffer[offset + 1] == '\n') {
                offset += 1;
            }
        } else {
            if (ch > ' ' && style > pLex->commentStyleMarker) {
                chPrevNonWhite = ch;
            }
            if (operatorLen > 1) {
                memcpy(&fmtbuf[fmtlen], textBuffer + offset, operatorLen);
                fmtlen += operatorLen;
                offset += operatorLen - 1;
                chPrevNonWhite = chPrev = fmtbuf[fmtlen - 1];
            } else {
                chPrev = ch;
                fmtbuf[fmtlen++] = static_cast<char>(ch);
            }
        }
        if (spaceOption & SpaceOption_NewLineAfter) {
            blockLevel += spaceOption & SpaceOption_IndentAfter;
            chPrev = '\n';
            if ((!commentEndEOL && style <= pLex->commentStyleMarker) ||
                (style >= pLex->stringStyleFirst && style <= pLex->stringStyleLast)) {
                chPrev = '\r';
            }
            commentEndEOL = false;
            defaultCase = false;
            memcpy(&fmtbuf[fmtlen], &eol, 2);
            fmtlen += eolWidth;
        } else if (spaceOption & SpaceOption_SpaceAfter) {
            chPrev = ' ';
            fmtbuf[fmtlen++] = ' ';
        }
        stylePrev = style;
        styleBefore = style;
    }
    if (fmtlen != 0) {
        output += std::string_view{fmtbuf, fmtlen};
    }
}

inline bool RunStrategy(MainFrame& frame, const MultiPadLexerMetadata& styles, bool pretty, FormatStrategy strategy) {
    HWND editor = nullptr;
    SciFnDirect direct = nullptr;
    sptr_t pointer = 0;
    if (strategy == FormatStrategy::BaselineProxy) {
        editor = frame.plugins.proxy;
    } else {
        editor = reinterpret_cast<HWND>(frame.plugins.Message(MPM_GETEDITORWINDOW, 0, 0));
        if (!editor) return false;
        direct = reinterpret_cast<SciFnDirect>(SendMessageW(editor, SCI_GETDIRECTFUNCTION, 0, 0));
        pointer = direct ? SendMessageW(editor, SCI_GETDIRECTPOINTER, 0, 0) : 0;
    }
    const auto send = [editor, direct, pointer](UINT message, WPARAM w = 0, LPARAM l = 0) -> LRESULT {
        return (direct && pointer) ? direct(pointer, message, w, l) : SendMessageW(editor, message, w, l);
    };

    auto start = send(SCI_GETSELECTIONSTART), end = send(SCI_GETSELECTIONEND);
    if (start == end) {
        start = 0;
        end = send(SCI_GETLENGTH);
    }
    if (start >= end) return false;
    send(SCI_COLOURISE, 0, end);
    const auto length = static_cast<size_t>(end - start);

    std::vector<char> vecStyled;
    std::unique_ptr<char[]> owStyled;
    char* styledData = nullptr;
    if (strategy == FormatStrategy::BaselineProxy) {
        vecStyled.assign(length * 2 + 2, '\0');
        styledData = vecStyled.data();
        char* text = styledData + length + 1;
        Sci_TextRangeFull range{{start, end}, text};
        send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range));
        const auto pDirect = reinterpret_cast<SciFnDirect>(send(SCI_GETDIRECTFUNCTION));
        const auto pPtr = send(SCI_GETDIRECTPOINTER);
        for (size_t i = 0; i < length; ++i)
            styledData[i] = static_cast<char>(pDirect(pPtr, SCI_GETSTYLEINDEXAT, start + i, 0));
    } else if (strategy == FormatStrategy::NativeVecNoReserve) {
        vecStyled.assign(length * 2 + 2, '\0');
        styledData = vecStyled.data();
        Sci_TextRangeFull range{{start, end}, styledData};
        if (send(SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range)) != static_cast<LRESULT>(length))
            return false;
    } else {
        owStyled = std::make_unique_for_overwrite<char[]>(length * 2 + 2);
        styledData = owStyled.get();
        Sci_TextRangeFull range{{start, end}, styledData};
        if (send(SCI_GETSTYLEDTEXTFULL, 0, reinterpret_cast<LPARAM>(&range)) != static_cast<LRESULT>(length))
            return false;
    }
    const char* text = styledData + length + 1;

    std::string output;
    if (strategy == FormatStrategy::NativeReserveLength) {
        output.reserve(length);
    } else if (strategy == FormatStrategy::NativeReservePretty15x) {
        output.reserve(pretty ? length + length / 2 : length);
    }

    if (pretty) {
        CodePretty(output, &styles, styledData, length, static_cast<unsigned>(send(SCI_GETEOLMODE)),
                   send(SCI_GETUSETABS) != 0, static_cast<unsigned>(send(SCI_GETTABWIDTH)));
    } else {
        int previous = 0, previousStyle = static_cast<uint8_t>(styledData[0]);
        for (size_t i = 0; i < length; ++i) {
            const auto style = static_cast<uint8_t>(styledData[i]);
            if (style > styles.commentStyleMarker) {
                unsigned char character = text[i];
                if (character == '\\' && style != styles.escapeCharacterStyle && i + 1 < length &&
                    (text[i + 1] == '\n' || text[i + 1] == '\r')) {
                    i += (text[i + 1] == '\r' && i + 2 < length && text[i + 2] == '\n') ? 2 : 1;
                    continue;
                }
                int spacing = style != previousStyle ? AddStyleSeparator(&styles, character, previous, style) : 0;
                if (spacing & SpaceOption_SpaceBefore) output += ' ';
                output += character;
                previous = character;
                if (spacing & SpaceOption_SpaceAfter) {
                    output += ' ';
                    previous = ' ';
                }
            }
            previousStyle = style;
        }
    }
    if (output == std::string_view(text, length)) return true;
    send(SCI_BEGINUNDOACTION);
    send(SCI_SETTARGETRANGE, start, end);
    send(SCI_REPLACETARGET, output.size(), reinterpret_cast<LPARAM>(output.data()));
    send(SCI_SETSEL, start, start + output.size());
    send(SCI_ENDUNDOACTION);
    return true;
}
} // namespace format_kernel

struct Workload {
    const char* name;
    const wchar_t* scheme;
    std::string input;
    bool pretty;
    int eolMode;
};

inline FormatSample MeasureFormat(MainFrame& frame, EditorDocument& doc, const Workload& work,
                                  std::optional<FormatStrategy> strategy, UINT dllCommandId) {
    using Clock = std::chrono::steady_clock;
    if (!SelectDocumentScheme(doc, work.scheme)) throw std::runtime_error("Unknown workload scheme.");
    doc.Load({work.input});
    doc.Send(SCI_SETEOLMODE, work.eolMode);
    doc.Send(SCI_SETTABWIDTH, 4);
    doc.Send(SCI_SETUSETABS, FALSE);
    doc.Send(SCI_EMPTYUNDOBUFFER);
    doc.Send(SCI_SETSAVEPOINT);
    doc.Send(SCI_GOTOPOS, 0);
    doc.Send(SCI_COLOURISE, 0, doc.Send(SCI_GETLENGTH));

    MultiPadLexerMetadata styles{};
    if (!frame.plugins.Message(MPM_GETLEXERMETADATA, 0, reinterpret_cast<LPARAM>(&styles)))
        throw std::runtime_error("MPM_GETLEXERMETADATA failed.");

    FormatSample sample;
    sample.privateBefore = transformtest::PrivateBytes();
    std::atomic<SIZE_T> peak{sample.privateBefore};
    std::jthread sampler([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                     sizeof(memory))) {
                peak.store((std::max)(peak.load(), memory.PrivateUsage));
            }
            Sleep(1);
        }
    });

    const auto cpuStart = transformtest::CpuMilliseconds();
    const auto begin = Clock::now();
    if (strategy) {
        format_kernel::RunStrategy(frame, styles, work.pretty, *strategy);
    } else {
        frame.SendMessage(WM_COMMAND, dllCommandId);
    }
    sample.callbackMs = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    sample.cpuMs = transformtest::CpuMilliseconds() - cpuStart;
    sampler.request_stop();
    sampler.join();
    sample.peakPrivate = peak.load();

    const auto after = webtoolstest::CaptureStyledSnapshot(doc);
    sample.outputSize = after.text.size();
    sample.textHash = after.textHash;
    sample.styleHash = after.styleHash;

    if (doc.Send(SCI_CANUNDO)) {
        doc.Send(SCI_UNDO);
        const auto undone = webtoolstest::CaptureStyledSnapshot(doc);
        sample.undoneHash = undone.textHash;
    } else {
        sample.undoneHash = after.textHash;
    }
    return sample;
}

inline double Percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t idx = static_cast<size_t>((values.size() - 1) * p);
    return values[idx];
}

inline std::vector<Workload> BuildWorkloads() {
    std::string jsonMin = "[";
    for (int i = 0; i < 4000; ++i) {
        if (i) jsonMin += ',';
        jsonMin += R"({"id":)" + std::to_string(i) + R"(,"name":"项目😀","tags":["a","b",true,null]})";
    }
    jsonMin += "]";

    std::string jsonPretty = "[\n";
    for (int i = 0; i < 3000; ++i) {
        jsonPretty += "\t{\n\t\t\"id\": " + std::to_string(i) + ",\n\t\t\"label\": \"中文😀\",\n\t\t\"vals\": [1, 2, 3]\n\t}";
        jsonPretty += (i + 1 < 3000 ? ",\n" : "\n");
    }
    jsonPretty += "]";

    std::string jsMixed;
    for (int i = 0; i < 2500; ++i) {
        jsMixed += "// 注释 😀\r\nfunction fn" + std::to_string(i) +
                   "(a,b){if(a===1&&b!==2){return \"中文😀\"+a;}else{return b>>>=1;}}\r\n";
    }

    std::string cssDense;
    for (int i = 0; i < 2500; ++i) {
        cssDense += "/* 样式 😀 */.c" + std::to_string(i) + ">.t+span{width:calc(100% - 8px);content:\"中文\";color:red!important;}\r\n";
    }

    std::string jsLarge;
    jsLarge.reserve(1100000);
    for (int i = 0; i < 11000; ++i) {
        jsLarge += "function f" + std::to_string(i) + "(x,y){const z=x+y;if(z>10){return z*2;}return z-1;}\n";
    }

    return {
        {"json-minified-pretty", L"JSON", jsonMin, true, SC_EOL_LF},
        {"json-pretty-compress", L"JSON", jsonPretty, false, SC_EOL_LF},
        {"js-mixed-unicode-crlf-pretty", L"JavaScript", jsMixed, true, SC_EOL_CRLF},
        {"css-dense-pretty", L"CSS", cssDense, true, SC_EOL_CRLF},
        {"js-large-1m-pretty", L"JavaScript", jsLarge, true, SC_EOL_LF},
        {"js-large-1m-compress", L"JavaScript", jsLarge, false, SC_EOL_LF},
    };
}

} // namespace webtoolsbench

inline void RunWebToolsBenchmarks(MainFrame& frame) {
    using namespace webtoolsbench;
    auto* doc = frame.NewDocument();
    if (!doc) throw std::runtime_error("Cannot create WebTools benchmark document.");
    frame.ShowWindow(SW_SHOWNORMAL);

    const auto plugin = std::find_if(frame.plugins.plugins.begin(), frame.plugins.plugins.end(),
        [](const PluginHost::Plugin& candidate) { return candidate.module == L"WebTools.dll"; });
    if (plugin == frame.plugins.plugins.end()) throw std::runtime_error("WebTools.dll is not loaded.");
    const UINT compressCmd = GetMenuItemID(plugin->submenu, 0);
    const UINT prettyCmd = GetMenuItemID(plugin->submenu, 1);

    printf("WEBTOOLS_ENV,build_type=%s,ptr_bits=%zu\n",
#ifdef NDEBUG
           "Release/RelWithDebInfo",
#else
           "Debug",
#endif
           sizeof(void*) * 8);
    fflush(stdout);

    // Part 1: Read-only layout equivalence and latency across sizes
    {
        std::string payload;
        for (int i = 0; i < 12000; ++i) {
            payload += "// 中文😀\r\nfunction f(a,b){return a+b;}\r\n";
        }
        for (size_t targetSize : {size_t(65536), size_t(262144), size_t(1048576)}) {
            std::string chunk = payload;
            while (chunk.size() < targetSize) chunk += payload;
            chunk.resize(targetSize);
            if (!SelectDocumentScheme(*doc, L"JavaScript")) throw std::runtime_error("Scheme error.");
            doc->Load({chunk});
            doc->Send(SCI_COLOURISE, 0, doc->Send(SCI_GETLENGTH));

            uint64_t expectedText = 0, expectedStyle = 0;
            for (int iter = 0; iter < 5; ++iter) {
                for (ReadMode mode : {ReadMode::ProxyLegacy, ReadMode::ProxyInterleaved, ReadMode::NativeNonInterleaved}) {
                    const auto s = MeasureRead(frame, *doc, mode, false);
                    if (expectedText == 0) {
                        expectedText = s.textHash;
                        expectedStyle = s.styleHash;
                    } else if (s.textHash != expectedText || s.styleHash != expectedStyle) {
                        throw std::runtime_error("Read hash mismatch between layouts.");
                    }
                    const char* modeName = mode == ReadMode::ProxyLegacy         ? "proxy-legacy"
                                         : mode == ReadMode::ProxyInterleaved    ? "proxy-interleaved"
                                                                                 : "native-noninterleaved";
                    printf("READ,%s,bytes=%zu,iter=%d,ms=%.6f,cpu_ms=%.6f,text_hash=%016llx,style_hash=%016llx\n",
                           modeName, targetSize, iter, s.ms, s.cpuMs,
                           static_cast<unsigned long long>(s.textHash),
                           static_cast<unsigned long long>(s.styleHash));
                    fflush(stdout);
                }
            }
        }
    }

    // Part 2: Format strategy alternating benchmark (5 iterations per workload)
    const auto workloads = BuildWorkloads();
    constexpr FormatStrategy strategies[]{
        FormatStrategy::BaselineProxy,
        FormatStrategy::NativeVecNoReserve,
        FormatStrategy::NativeOverwriteNoReserve,
        FormatStrategy::NativeReserveLength,
        FormatStrategy::NativeReservePretty15x,
    };
    auto strategyName = [](FormatStrategy s) {
        switch (s) {
        case FormatStrategy::BaselineProxy: return "baseline-proxy";
        case FormatStrategy::NativeVecNoReserve: return "native-vec-no-reserve";
        case FormatStrategy::NativeOverwriteNoReserve: return "native-overwrite-no-reserve";
        case FormatStrategy::NativeReserveLength: return "native-reserve-len";
        case FormatStrategy::NativeReservePretty15x: return "native-reserve-1.5x";
        }
        return "unknown";
    };

    printf("FORMAT_HEADER,workload,variant,iter,input_bytes,output_bytes,callback_ms,cpu_ms,private_before,peak_private,text_hash,style_hash,undone_hash\n");
    for (const auto& work : workloads) {
        uint64_t expectedText = 0, expectedStyle = 0, expectedUndone = 0;
        std::vector<double> dllSamples;
        std::vector<double> stratSamples[5];

        for (int iter = 0; iter < 5; ++iter) {
            // Alternate order across iterations
            for (int step = 0; step < 5; ++step) {
                const int idx = (iter % 2 == 0) ? step : (4 - step);
                const auto strat = strategies[idx];
                const auto sample = MeasureFormat(frame, *doc, work, strat, 0);
                if (expectedText == 0) {
                    expectedText = sample.textHash;
                    expectedStyle = sample.styleHash;
                    expectedUndone = sample.undoneHash;
                } else if (sample.textHash != expectedText || sample.styleHash != expectedStyle ||
                           sample.undoneHash != expectedUndone) {
                    throw std::runtime_error(std::string("Format equivalence mismatch on ") + work.name);
                }
                stratSamples[idx].push_back(sample.callbackMs);
                printf("FORMAT,%s,%s,%d,%zu,%zu,%.6f,%.6f,%zu,%zu,%016llx,%016llx,%016llx\n",
                       work.name, strategyName(strat), iter, work.input.size(), sample.outputSize,
                       sample.callbackMs, sample.cpuMs, static_cast<size_t>(sample.privateBefore),
                       static_cast<size_t>(sample.peakPrivate), static_cast<unsigned long long>(sample.textHash),
                       static_cast<unsigned long long>(sample.styleHash),
                       static_cast<unsigned long long>(sample.undoneHash));
            }
            const auto dllSample = MeasureFormat(frame, *doc, work, std::nullopt, work.pretty ? prettyCmd : compressCmd);
            if (dllSample.textHash != expectedText || dllSample.styleHash != expectedStyle ||
                dllSample.undoneHash != expectedUndone) {
                throw std::runtime_error(std::string("WebTools.dll output mismatch on ") + work.name);
            }
            dllSamples.push_back(dllSample.callbackMs);
            printf("FORMAT,%s,webtools-dll,%d,%zu,%zu,%.6f,%.6f,%zu,%zu,%016llx,%016llx,%016llx\n",
                   work.name, iter, work.input.size(), dllSample.outputSize,
                   dllSample.callbackMs, dllSample.cpuMs, static_cast<size_t>(dllSample.privateBefore),
                   static_cast<size_t>(dllSample.peakPrivate), static_cast<unsigned long long>(dllSample.textHash),
                   static_cast<unsigned long long>(dllSample.styleHash),
                   static_cast<unsigned long long>(dllSample.undoneHash));
        }
        for (int idx = 0; idx < 5; ++idx) {
            printf("SUMMARY,%s,%s,median_ms=%.6f,p95_ms=%.6f\n", work.name, strategyName(strategies[idx]),
                   Percentile(stratSamples[idx], 0.5), Percentile(stratSamples[idx], 0.95));
        }
        printf("SUMMARY,%s,webtools-dll,median_ms=%.6f,p95_ms=%.6f\n", work.name,
               Percentile(dllSamples, 0.5), Percentile(dllSamples, 0.95));
        fflush(stdout);
    }

    doc->Send(SCI_SETSAVEPOINT);
    doc->encodingDirty = false;
    frame.Close(frame.tabs.GetActivePage(), false);
}
