#include "VectorISA.h"
#include "WordList.h"
#include "hwy/per_target.h"
#include "hwy/targets.h"
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
void Check(std::string_view text)
{
    size_t words = 0;
    bool separator = true;
    std::vector<uint32_t> expected;
    std::string lower(text);
    for (size_t i = 0; i < text.size(); ++i)
    {
        const unsigned char c = text[i];
        words += separator && c > ' ';
        separator = c <= ' ';
        if (c >= 'A' && c <= 'Z')
        {
            lower[i] += 'a' - 'A';
        }
        if (c == '\n' || (c == '\r' && (i + 1 == text.size() || text[i + 1] != '\n')))
        {
            expected.push_back(static_cast<uint32_t>(i + 1));
        }
    }
    if (CountKeywordStarts(text.data(), text.size()) != words || simd::WordCount(text.data(), text.size()) != words)
    {
        throw std::runtime_error("keyword count");
    }
    std::string folded(text);
    simd::FoldAscii(folded.data(), folded.size());
    if (folded != lower)
    {
        throw std::runtime_error("ASCII folding");
    }
    std::vector<uint32_t> ends;
    simd::IndexLines(text, 1, true, ends);
    if (ends != expected)
    {
        throw std::runtime_error("byte line offsets");
    }
    std::u16string wide;
    for (unsigned char c : text)
    {
        wide.push_back(c);
    }
    for (auto& offset : expected)
    {
        offset *= 2;
    }
    const auto original = wide;
    for (bool little : {true, false})
    {
        ends.clear();
        simd::IndexLines({reinterpret_cast<const char*>(wide.data()), wide.size() * 2}, 2, little, ends);
        if (ends != expected)
        {
            throw std::runtime_error("UTF-16 line offsets");
        }
        simd::SwapUtf16(wide.data(), wide.size());
    }
    if (wide != original)
    {
        throw std::runtime_error("UTF-16 swap");
    }
}
} // namespace

int main()
{
    const auto targets = hwy::SupportedAndGeneratedTargets();
    if (targets.empty())
    {
        return 1;
    }
    for (const auto target : targets)
    {
        hwy::SetSupportedTargetsForTest(target);
        std::cout << hwy::TargetName(target) << '\n';
        std::string corpus;
        for (int i = 0; i < 256; ++i)
        {
            corpus.push_back(static_cast<char>(i));
        }
        for (size_t n = 0; n <= 256; ++n)
        {
            Check(std::string_view(corpus).substr(256 - n));
            Check(std::string(n, 'A') + "\r\n中\tX\r\r\n\n");
            Check(std::string(n, ' ') + "ABC");
        }
        // Saturate all eight possible word starts per vector across multiple reductions.
        std::string dense;
        for (size_t i = 0; i < 8192; ++i)
        {
            dense += "a ";
        }
        Check(dense);
        Check(std::string(65536, 'a'));
        Check(std::string(65536, '\r'));
        Lexilla::WordList list;
        if (!list.Set("ALPHA\t中文  A_LONG_KEYWORD_CROSSING_A_VECTOR\nBETA",
                      Lexilla::WordList::KeywordAttr_MakeLower) ||
            !list.InList("alpha") || !list.InList("中文") || !list.InList("a_long_keyword_crossing_a_vector") ||
            !list.InList("beta") || list.InList("BETA") || hwy::DispatchedTarget() != target)
        {
            throw std::runtime_error("WordList or Highway dispatch");
        }
    }
    hwy::SetSupportedTargetsForTest(0);
}
