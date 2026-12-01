#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <new>
#include <compare>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <random>
#include <chrono>
#include <algorithm>
#include "Debugging.h"
#include "Position.h"
#include "Selection.h"

using namespace Scintilla::Internal;
static int failAllocation = -1;
void* operator new(std::size_t size) {
    if (failAllocation == 0) { failAllocation = -1; throw std::bad_alloc(); }
    if (failAllocation > 0) --failAllocation;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

template<bool metrics = true>
static void Reference(std::vector<SelectionRange>& ranges, size_t& main, size_t& comparisons, size_t& moves) {
    for (size_t i = 0; i + 1 < ranges.size(); ++i) {
        if (ranges[i].Empty()) {
            size_t j = i + 1;
            while (j < ranges.size()) {
                if constexpr (metrics) ++comparisons;
                if (ranges[i] == ranges[j]) {
                    if constexpr (metrics) moves += ranges.size() - j - 1;
                    ranges.erase(ranges.begin() + j);
                    if (main >= j) --main;
                } else ++j;
            }
        }
    }
}

static void Check(const std::vector<SelectionRange>& ranges, size_t main, int failure = -1) {
    auto expected = ranges;
    size_t expectedMain = main, comparisons = 0, moves = 0;
    Reference(expected, expectedMain, comparisons, moves);
    Selection actual;
    actual.SetRanges(ranges);
    actual.SetMain(main);
    actual.selType = main % 3 == 0 ? Selection::SelTypes::rectangle : main % 3 == 1 ? Selection::SelTypes::lines : Selection::SelTypes::stream;
    const auto expectedType = actual.selType == Selection::SelTypes::lines &&
        std::all_of(expected.begin(), expected.end(), [](const auto& range) { return range.Empty(); }) ? Selection::SelTypes::stream : actual.selType;
    failAllocation = failure;
    actual.RemoveDuplicates();
    failAllocation = -1;
    if (actual.Count() != expected.size() || actual.Main() != expectedMain || actual.selType != expectedType) std::abort();
    for (size_t i = 0; i < expected.size(); ++i)
        if (actual.Range(i) != expected[i]) std::abort();
}

int main(int argc, char**) {
    std::mt19937 random(137);
    for (size_t count : {1U, 10U, 63U, 64U, 100U, 1000U}) {
        for (int mode = 0; mode < 5; ++mode) {
            std::vector<SelectionRange> ranges;
            for (size_t i = 0; i < count; ++i) {
                const SelectionPosition caret(mode == 0 ? static_cast<Sci::Position>(i) : mode == 1 ? 0 : random() % 15,
                    mode == 1 ? 0 : random() % 4);
                ranges.emplace_back(caret, mode == 3 && i % 3 == 0 ? SelectionPosition(caret.Position() + 1) : caret);
            }
            for (size_t main = 0; main < count; ++main) Check(ranges, main);
            for (int failure = 0; failure < 40; ++failure) Check(ranges, count / 2, failure);
        }
    }
    for (int iteration = 0; iteration < 1000; ++iteration) {
        std::vector<SelectionRange> ranges;
        const size_t count = 1 + random() % 300;
        for (size_t i = 0; i < count; ++i) {
            const SelectionPosition caret(random() % 100, random() % 4);
            ranges.emplace_back(caret, random() % 5 ? caret : SelectionPosition(random() % 100));
        }
        Check(ranges, random() % count);
    }
    if (argc == 1) return 0;
    std::puts("count,mode,round,baseline_us,optimized_us,comparisons,moves");
    for (size_t count : {1U, 10U, 100U, 1000U, 10000U}) {
        for (int mode = 0; mode < 3; ++mode) {
            std::vector<SelectionRange> ranges;
            for (size_t i = 0; i < count; ++i) ranges.emplace_back(SelectionPosition(mode == 0 ? i : mode == 1 ? 0 : i % 100));
            auto measured = ranges;
            size_t metricMain = 0, comparisons = 0, moves = 0;
            Reference(measured, metricMain, comparisons, moves);
            for (int round = -3; round < 30; ++round) {
                auto reference = ranges;
                Selection actual;
                actual.SetRanges(ranges);
                size_t main = 0, unusedComparisons = 0, unusedMoves = 0;
                double elapsed[2]{};
                for (int step = 0; step < 2; ++step) {
                    const int which = (step + (round & 1)) & 1;
                    const auto start = std::chrono::steady_clock::now();
                    if (which == 0) Reference<false>(reference, main, unusedComparisons, unusedMoves);
                    else actual.RemoveDuplicates();
                    elapsed[which] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
                }
                if (actual.Count() != reference.size()) std::abort();
                for (size_t i = 0; i < reference.size(); ++i)
                    if (actual.Range(i) != reference[i]) std::abort();
                if (round >= 0) std::printf("%zu,%d,%d,%.3f,%.3f,%zu,%zu\n", count, mode, round, elapsed[0], elapsed[1], comparisons, moves);
            }
        }
    }
}
