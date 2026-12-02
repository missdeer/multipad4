#pragma once
#include "SciLexer.h"
#include "WordList.h"
#include "LexerModule.h"
#include "LexerMetrics.h"
using namespace Scintilla;
using namespace Scintilla::Internal;
namespace lexerCheckpointTests {
static void Require(bool value) { if (!value) throw std::runtime_error("Lexer checkpoint regression"); }
struct Fixture {
    Document document{DocumentOption::Default};
    LexerInstance lexer;
    explicit Fixture(int language, const std::string &text) : lexer(Lexilla::LexerModule::Find(language)->Create()) {
        document.SetDBCSCodePage(65001);
        lexer->PropertySet("fold", "1");
        lexer->PropertySet("lexer.lang", language == SCLEX_HTML ? "\x0e\x01" : "3");
        lexer->WordListSet(0, 0, language == SCLEX_HTML ? "div script style" : "const function return");
        if (language == SCLEX_HTML) lexer->WordListSet(2, 0, "const function return");
        document.InsertString(0, text);
        Colour(0);
    }
    void Colour(Sci_Position start) {
        const int style = start ? document.StyleAt(start-1) : 0;
        std::optional<lexerMetrics::Scope> metrics;
        if (lexerMetrics::enabled) metrics.emplace(start, document.Length()-start);
        lexer->Lex(start, document.Length()-start, style, &document);
        if (metrics) metrics->Fold();
        lexer->Fold(start, document.Length()-start, style, &document);
        if (metrics) metrics->EndFold();
    }
    std::vector<int> Snapshot() {
        std::vector<int> result;
        for (Sci_Position i=0;i<document.Length();++i) result.push_back(document.StyleAt(i));
        for (Sci_Line line=0;line<document.LinesTotal();++line) {
            result.push_back(document.GetLineState(line)); result.push_back(document.GetLevel(line));
        }
        return result;
    }
    std::string Text() {
        std::string result(document.Length(), '\0');
        document.GetCharRange(result.data(),0,document.Length()); return result;
    }
};
static std::string Corpus(int language, int lines) {
    std::string text = language == SCLEX_HTML ? "<script>\nconst x = `outer ${\n" : "const x = `outer ${\n";
    for (int i=0;i<lines;++i) text += "    ({value: `inner ${42}`, pattern: /a+/g}),\n";
    text += "0}`;\n";
    if (language==SCLEX_HTML) text += "</script>\n<style>div { color: red; }</style>\n";
    return text;
}
static void Regression() {
    for (int language : {SCLEX_JAVASCRIPT, SCLEX_HTML}) {
        for (const auto* suffix : {"()", ": 42", "?() : 42"}) {
            std::string lookahead = language==SCLEX_HTML ? "<script>\nconst x = `outer ${\nfoo" : "const x = `outer ${\nfoo";
            lookahead += std::string(300,'\n'); lookahead += suffix;
            lookahead += "\n0}`;\n";
            if(language==SCLEX_HTML) lookahead += "</script>\n";
            Fixture dependent(language,lookahead);
            const auto position=lookahead.find(suffix);
            dependent.document.DeleteChars(position,1); dependent.document.InsertString(position,"+");
            dependent.Colour(dependent.document.LineStart(dependent.document.LineFromPosition(position)));
            Fixture full(language,dependent.Text()); Require(dependent.Snapshot()==full.Snapshot());
        }
        Fixture incremental(language, Corpus(language, 1024));
        std::mt19937 random(135);
        for (int change=0;change<60;++change) {
            const auto at=incremental.document.LineStart(600 + random()%400)+4;
            const std::string insertion = change%3 == 0 ? "/* comment\n nested */ " : change%3 == 1 ? "`open ${\n" : "} ` ";
            incremental.document.InsertString(at,insertion);
            incremental.Colour(incremental.document.LineStart(incremental.document.LineFromPosition(at)));
            Fixture fresh(language,incremental.Text());
            if(incremental.Snapshot()!=fresh.Snapshot()) { std::fprintf(stderr,"language=%d change=%d insert\n",language,change); Require(false); }
            incremental.document.Undo();
            incremental.Colour(incremental.document.LineStart(incremental.document.LineFromPosition(at)));
            Fixture undone(language,incremental.Text()); Require(incremental.Snapshot()==undone.Snapshot());
            incremental.document.Redo();
            incremental.Colour(incremental.document.LineStart(incremental.document.LineFromPosition(at)));
            Fixture redone(language,incremental.Text()); Require(incremental.Snapshot()==redone.Snapshot());
            // Close and reopen a different document/lexer instance while the first retains checkpoints.
            Fixture peer(language==SCLEX_HTML ? SCLEX_JAVASCRIPT : SCLEX_HTML,Corpus(language==SCLEX_HTML ? SCLEX_JAVASCRIPT : SCLEX_HTML,300));
        }
        const auto start = incremental.document.LineStart(650), end = incremental.document.LineStart(700);
        incremental.document.DeleteChars(start,end-start);
        incremental.Colour(start);
        Fixture deleted(language,incremental.Text()); Require(incremental.Snapshot()==deleted.Snapshot());
        incremental.document.Undo(); incremental.Colour(start);
        Fixture restored(language,incremental.Text()); Require(incremental.Snapshot()==restored.Snapshot());
        incremental.lexer->WordListSet(0,0,"changed const return");
        incremental.lexer->PropertySet("lexer.lang",language==SCLEX_HTML ? "\x0e\x01" : "0");
        incremental.document.SetDBCSCodePage(0);
        incremental.Colour(0);
        std::string deep = language==SCLEX_HTML ? "<script>\r\nconst x = " : "const x = ";
        for (int depth=0;depth<300;++depth) deep += "`a ${";
        for (int line=0;line<512;++line) deep += "\r\n({word: '中文😀'}),";
        for (int depth=0;depth<300;++depth) deep += "0}`";
        deep += ";\r\n";
        if (language==SCLEX_HTML) deep += "</script>\r\n";
        Fixture nested(language,deep);
        const auto nestedAt=nested.document.LineStart(400)+3;
        nested.document.InsertString(nestedAt," "); nested.Colour(nested.document.LineStart(400));
        Fixture nestedFresh(language,nested.Text()); Require(nested.Snapshot()==nestedFresh.Snapshot());
    }
}
inline void Benchmark() {
    std::puts("language,lines,round,microseconds,backtrack_bytes,submitted_bytes");
    for(int language:{SCLEX_JAVASCRIPT,SCLEX_HTML}) for(int lines:{32,1024,16384}) {
        Fixture fixture(language,Corpus(language,lines));
        const auto at=fixture.document.LineStart(lines-8)+4;
        for(int round=-3;round<30;++round){
            fixture.document.InsertString(at,"x");
            if (lexerMetrics::enabled) lexerMetrics::Reset();
            const auto begin=std::chrono::steady_clock::now();
            fixture.Colour(fixture.document.LineStart(fixture.document.LineFromPosition(at)));
            const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
            const auto counts = lexerMetrics::counters;
            fixture.document.DeleteChars(at,1);
            fixture.Colour(fixture.document.LineStart(fixture.document.LineFromPosition(at)));
            if(round>=0)std::printf("%d,%d,%d,%.3f,%llu,%llu\n",language,lines,round,us,
                static_cast<unsigned long long>(counts.backtrackBytes), static_cast<unsigned long long>(counts.submittedBytes));
        }
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](FILETIME value) { return (static_cast<unsigned long long>(value.dwHighDateTime) << 32) | value.dwLowDateTime; };
    PROCESS_MEMORY_COUNTERS memory{}; memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
    std::fprintf(stderr, "cpu_seconds=%.6f,peak_private_bytes=%zu,peak_working_set_bytes=%zu\n",
        (ticks(kernel)+ticks(user))/10000000.0,memory.PeakPagefileUsage,memory.PeakWorkingSetSize);
}

}
