#pragma once
#include "ChunkedBuffer.h"
#include <thread>
#include <atomic>

inline void RunChunkedBufferTests() {
    using namespace Scintilla::Internal;
    const auto require=[](bool value){if(!value)throw std::runtime_error("Chunked byte storage regression");};
    ChunkedBuffer buffer;
    std::string expected(2*1024*1024,'x');
    for(size_t at=0;at+8<expected.size();at+=32767) expected.replace(at,8,"\r\n中文");
    buffer.InsertFromArray(0,expected.data(),expected.size());
    std::mt19937 random(134);
    for(int edit=0;edit<2000;++edit) {
        const size_t position=edit%3 ? random()%(expected.size()+1) : edit%2 ? 0 : expected.size();
        if(edit%4 && position<expected.size()) {
            const size_t count=std::min<size_t>(random()%70+1,expected.size()-position);
            buffer.DeleteRange(position,count); expected.erase(position,count);
        } else {
            const std::string text=edit%2 ? "\r\n中文😀" : "word{}";
            buffer.InsertFromArray(position,text.data(),text.size()); expected.insert(position,text);
        }
        require(buffer.Length()==static_cast<ptrdiff_t>(expected.size()));
        const size_t start=random()%expected.size(), length=std::min<size_t>(1000,expected.size()-start);
        std::string slice(length,'\0');buffer.GetRange(slice.data(),start,length);
        require(slice==expected.substr(start,length));
        if(edit%100==0) require(std::string_view(buffer.BufferPointer(),buffer.Length())==expected);
        require(std::string_view(buffer.RangePointer(start,length),length)==expected.substr(start,length));
    }
    require(std::string_view(buffer.BufferPointer(),buffer.Length())==expected);
    std::atomic<bool> parallelValid{true};
    std::vector<std::thread> readers;
    for(int worker=0;worker<8;++worker)readers.emplace_back([&,worker]{
        for(size_t offset=worker;offset+128<expected.size();offset+=8191) {
            std::array<char,128> bytes;buffer.GetRange(bytes.data(),offset,bytes.size());
            if(std::string_view(bytes.data(),bytes.size())!=std::string_view(expected).substr(offset,bytes.size()))parallelValid=false;
            if(buffer.ValueAt(offset)!=expected[offset])parallelValid=false;
        }
    });
    for(auto& reader:readers)reader.join();require(parallelValid);
    buffer.DeleteRange(0,buffer.Length()); require(buffer.Length()==0);
    buffer.InsertFromArray(0,"restored",8); require(std::string_view(buffer.BufferPointer(),8)=="restored");
}

inline void SetStorageLayout(Scintilla::Internal::Document& document, std::string_view layout, Sci::Position gap)
{
    const auto moveGap = [&](Sci::Position at)
    {
        document.InsertString(at, "!");
        document.DeleteChars(at, 1);
    };
    if (layout == "gap")
    {
        moveGap(gap);
    }
    else if (layout == "chunked")
    {
        // Promotion requires two moves of more than 1 MiB.
        moveGap(0);
        moveGap(document.Length());
    }
    Scintilla::SplitView bytes, styles;
    document.GetBufferView(bytes, styles);
    if ((bytes.provider != nullptr) != (layout == "chunked") ||
        (!bytes.provider && bytes.length1 != (layout == "gap" && gap != 0 ? static_cast<size_t>(gap) : bytes.length)))
    {
        throw std::runtime_error("Unexpected document storage layout");
    }
}

inline void CheckBraceLayouts()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    for (const size_t padding : {0, 1, 31, 32, 33, 63, 64, 65, 127, 128, 129})
    {
        const auto sample = "{" + std::string(padding, 'x') + "{}" + std::string(padding, 'y') + "}";
        const auto last = static_cast<Sci::Position>(sample.size() - 1);
        Document document(DocumentOption::Default);
        document.SetDBCSCodePage(65001);
        document.InsertString(0, sample);
        for (Sci::Position gap = 0; gap <= document.Length(); ++gap)
        {
            SetStorageLayout(document, "gap", gap);
            if (document.BraceMatch(0, -1) != last || document.BraceMatch(last, -1) != 0 ||
                document.BraceMatch(0, last) != last || document.BraceMatch(last, 0) != 0)
            {
                throw std::runtime_error("Brace mismatch at a vector or gap boundary");
            }
        }
    }
    constexpr size_t boundary = 24576; // First ChunkedBuffer leaf.
    std::string text(1024 * 1024 + 129, 'x');
    text.front() = '[';
    text[1] = ']'; // Different style.
    text[2] = ')';
    text[3] = '(';
    text.replace(boundary - 1, 2, "\x81]"); // CP932 trail byte at the gap or leaf boundary.
    text[boundary + 32] = '[';
    text[boundary * 2] = ']';
    text.replace(boundary * 3 - 1, 2, "\x81[");
    text[text.size() - 2] = '['; // Different style.
    text.back() = ']';
    for (const auto* layout : {"contiguous", "gap", "chunked"})
    {
        Document document(DocumentOption::Default);
        document.SetDBCSCodePage(932);
        document.InsertString(0, text);
        SetStorageLayout(document, layout, boundary);
        const auto last = document.Length() - 1;
        document.StartStyling(0);
        document.SetStyleFor(1, 1);
        document.SetStyleFor(1, 2);
        document.SetStyleFor(last - 3, 1);
        document.SetStyleFor(1, 2);
        document.SetStyleFor(1, 1);
        if (document.BraceMatch(0, -1) != last || document.BraceMatch(last, -1) != 0 ||
            document.BraceMatch(boundary + 32, -1) != boundary * 2 ||
            document.BraceMatch(boundary * 2, -1) != boundary + 32 || document.BraceMatch(2, -1) != -1 ||
            document.BraceMatch(3, -1) != -1)
        {
            throw std::runtime_error(std::string("Brace matching failed for ") + layout);
        }
    }
}

inline void RunChunkedDocumentTests() {
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    const auto require=[](bool value){if(!value)throw std::runtime_error("Chunked document regression");};
    Document document(DocumentOption::Default);
    document.SetDBCSCodePage(65001);
    std::string expected;
    for(int line=0;line<100000;++line) expected += "word 中文😀\r\n";
    document.InsertString(0,expected); document.SetSavePoint();
    std::mt19937 random(134);
    for(int edit=0;edit<120;++edit) {
        const auto before=expected;
        const size_t position=edit%3 ? random()%(expected.size()+1) : edit%2 ? 0 : expected.size();
        document.BeginUndoAction();
        if(edit%2 && position<expected.size()) {
            const auto count=std::min<size_t>(30,expected.size()-position);
            document.DeleteChars(position,count); expected.erase(position,count);
        } else {
            document.InsertString(position,"a\r\n中"); expected.insert(position,"a\r\n中");
        }
        document.EndUndoAction();
        const auto verify=[&](const std::string &bytes) {
            std::string actual(document.Length(),'\0'); document.GetCharRange(actual.data(),0,document.Length()); require(actual==bytes);
            std::vector<Sci::Position> starts{0};
            for(size_t at=0;at<bytes.size();++at) {
                if(bytes[at]=='\r') { if(at+1<bytes.size()&&bytes[at+1]=='\n')++at; starts.push_back(at+1); }
                else if(bytes[at]=='\n') starts.push_back(at+1);
            }
            require(document.LinesTotal()==static_cast<Sci::Line>(starts.size()));
            for(size_t line=0;line<starts.size();line+=97) require(document.LineStart(line)==starts[line]);
            const std::string pattern="word"; Sci::Position length=pattern.size();
            const auto found=document.FindText(0,document.Length(),pattern.data(),FindOption::MatchCase,&length);
            require(found==static_cast<Sci::Position>(bytes.find(pattern)));
        };
        verify(expected); document.Undo(); verify(before); document.Redo(); verify(expected);
        if(edit%10==0) require(std::string_view(document.BufferPointer(),document.Length())==expected);
    }
    Sci::Position size=1; const auto expectedAt=expected.find('a');
    require(document.FindText(0,document.Length(),"a",FindOption::MatchCase,&size)==static_cast<Sci::Position>(expectedAt));
    document.StartStyling(0); document.SetStyleFor(document.Length(),3);
    for(Sci::Position at=0;at<document.Length();at+=32767) require(document.StyleAt(at)==3);
    CheckBraceLayouts();
    Document legacy(DocumentOption::Default);
    legacy.SetDBCSCodePage(932);
    std::string legacyText;
    for(int i=0;i<600000;++i)legacyText+="\x81\x61";
    legacyText+=" ab"; legacy.InsertString(0,legacyText);
    legacy.InsertString(0,"!"); legacy.DeleteChars(0,1);
    legacy.InsertString(legacy.Length(),"!"); legacy.DeleteChars(legacy.Length()-1,1);
    Sci::Position asciiLength=1;
    require(legacy.FindText(0,legacy.Length(),"a",FindOption::MatchCase,&asciiLength)==legacy.Length()-2);
    asciiLength=1;
    require(legacy.FindText(legacy.Length(),0,"a",FindOption::MatchCase,&asciiLength)==legacy.Length()-2);
}

inline void BenchmarkStorageISA()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    using Clock = std::chrono::steady_clock;
    constexpr size_t size = 1024 * 1024;
    constexpr std::string_view line = "if (ready) { process(value); }\r\n";
    static_assert(size % line.size() == 0);
    std::string paste;
    paste.reserve(size);
    while (paste.size() < size)
    {
        paste += line;
    }
    const auto source = "{" + paste + "}";
    std::puts("layout,operation,bytes,iterations,us_per_op");
    for (const auto* layout : {"contiguous", "gap", "chunked"})
    {
        Document document(DocumentOption::Default);
        document.SetDBCSCodePage(65001);
        document.InsertString(0, source);
        constexpr Sci::Position middle = size / 2 + 1;
        SetStorageLayout(document, layout, middle);
        const auto at = std::string_view(layout) == "contiguous" ? document.Length() : middle;
        const auto measure = [&](const char* operation, size_t bytes, int iterations, auto run)
        {
            const auto begin = Clock::now();
            for (int i = 0; i < iterations; ++i)
            {
                run();
            }
            const auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - begin).count();
            std::printf("%s,%s,%zu,%d,%.6f\n", layout, operation, bytes, iterations, elapsed / iterations);
        };
        const auto last = document.Length() - 1;
        const auto match = [&](Sci::Position start, Sci::Position expected)
        {
            if (document.BraceMatch(start, -1) != expected)
            {
                throw std::runtime_error("Brace benchmark result mismatch");
            }
        };
        measure("brace_forward", source.size(), 8,
                [&]
                {
                    match(0, last);
                });
        measure("brace_reverse", source.size(), 8,
                [&]
                {
                    match(last, 0);
                });
        measure("edit_pair", 1, 512,
                [&]
                {
                    document.InsertString(at, "!");
                    document.DeleteChars(at, 1);
                });
        measure("insert", size, 1,
                [&]
                {
                    document.InsertString(at, paste);
                });
        auto expected = source;
        expected.insert(at, paste);
        if (document.Length() != static_cast<Sci::Position>(expected.size()) ||
            std::string_view(document.BufferPointer(), expected.size()) != expected ||
            document.LinesTotal() != static_cast<Sci::Line>(2 * size / line.size() + 1))
        {
            throw std::runtime_error("Storage benchmark insertion mismatch");
        }
    }
}

inline void BenchmarkChunkedDocument() {
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    std::puts("bytes,scenario,round,microseconds,checksum");
    for(size_t size:{128u,16u*1024*1024,128u*1024*1024}) {
        std::string text(size,'x');
        for(size_t at=0;at<text.size();at+=80) text[at]='\n';
        for(const auto* scenario:{"local","ends","multipoint","search","linear","search-edited","linear-edited"}) {
            Document document(DocumentOption::Default);
            document.SetDBCSCodePage(65001); document.SetUndoCollection(false);
            document.InsertString(0,text);
            if(std::string_view(scenario).ends_with("-edited")) {
                for(int edit=0;edit<2;++edit) {
                    const auto begin=std::chrono::steady_clock::now();
                    const auto position=edit ? document.Length() : 0;
                    document.InsertString(position,"!"); document.DeleteChars(position,1);
                    const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
                    std::printf("%zu,%s,%d,%.3f,0\n",size,edit ? "cold-second-jump" : "cold-first-jump",edit,us);
                }
            }
            for(int round=-3;round<20;++round) {
                unsigned long long checksum=0;
                const auto begin=std::chrono::steady_clock::now();
                if(std::string_view(scenario).starts_with("search")) {
                    Sci::Position length=1;
                    checksum=document.FindText(0,document.Length(),"z",FindOption::MatchCase,&length)+1;
                } else if(std::string_view(scenario).starts_with("linear")) {
                    document.InsertString(0,"!");
                    const auto* pointer=document.BufferPointer();
                    for(size_t at=0;at<static_cast<size_t>(document.Length());at+=4096) checksum+=static_cast<unsigned char>(pointer[at]);
                    document.DeleteChars(0,1);
                } else {
                    for(int edit=0;edit<32;++edit) {
                        const size_t position=std::string_view(scenario)=="local" ? size/2 :
                            std::string_view(scenario)=="ends" ? (edit%2 ? 0 : size) : (size/33)*(edit+1);
                        document.InsertString(position,"!"); checksum+=document.CharAt(position);
                        document.DeleteChars(position,1);
                    }
                }
                const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
                if(document.Length()!=static_cast<Sci::Position>(size))throw std::runtime_error("Storage benchmark size mismatch");
                if(round>=0)std::printf("%zu,%s,%d,%.3f,%llu\n",size,scenario,round,us,checksum);
            }
            std::string actual(size,'\0'); document.GetCharRange(actual.data(),0,size);
            if(actual!=text)throw std::runtime_error("Storage benchmark bytes differ");
        }
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks=[](FILETIME value){return (static_cast<unsigned long long>(value.dwHighDateTime)<<32)|value.dwLowDateTime;};
    PROCESS_MEMORY_COUNTERS memory{};memory.cb=sizeof(memory);GetProcessMemoryInfo(GetCurrentProcess(),&memory,sizeof(memory));
    std::fprintf(stderr,"cpu_seconds=%.6f,peak_private_bytes=%zu,peak_working_set_bytes=%zu\n",(ticks(kernel)+ticks(user))/10000000.0,memory.PeakPagefileUsage,memory.PeakWorkingSetSize);
}
