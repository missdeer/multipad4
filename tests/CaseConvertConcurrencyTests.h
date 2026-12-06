#pragma once

#include "../3rdparty/notepad4-scintilla/scintilla/src/CaseConvert.h"
#include <exception>
#include <latch>

static void CheckColdCaseConversion() {
    using namespace Scintilla::Internal;
    const std::string input = "Äpfel äPFEL Ωmega ωMEGA Straße STRASSE";
    const std::array<files::ReplacePattern, 3> patterns{{
        {"äpfel", "fruit", 0, false},
        {"ωmega", "letter", SCFIND_WHOLEWORD, false},
        {"(äpfel|ωmega)", "word", SCFIND_REGEXP | SCFIND_CXX11REGEX, true},
    }};
    const std::array<std::string, 3> expected{{
        "fruit fruit Ωmega ωMEGA Straße STRASSE",
        "Äpfel äPFEL letter letter Straße STRASSE",
        "word word word word Straße STRASSE",
    }};
    constexpr size_t workerCount = 12;
    std::array<std::pair<std::string, size_t>, workerCount> results;
    std::array<std::exception_ptr, workerCount> errors{};
    std::atomic<bool> cancel{false};
    std::latch ready(workerCount);
    std::latch start(1);
    Editor editor;
    std::vector<std::jthread> workers;
    workers.reserve(workerCount);
    try {
        for (size_t i = 0; i < workerCount; ++i) {
            workers.emplace_back([&, i] {
                ready.count_down();
                start.wait();
                try {
                    auto result = files::ReplaceContents({input}, patterns[i % patterns.size()], cancel);
                    results[i] = {std::move(result.text.utf8), result.replacements};
                    Require(CaseConvertString("ÄΩß", CaseConversion::upper) == "ÄΩSS");
                    Require(CaseConvertString("ÄΩ", CaseConversion::lower) == "äω");
                } catch (...) {
                    errors[i] = std::current_exception();
                }
            });
        }
    } catch (...) {
        start.count_down();
        throw;
    }
    ready.wait();
    start.count_down();
    const auto uiResult = editor.Replace(input, patterns[0]);
    workers.clear(); // Join before reading results or rethrowing worker failures.
    Require(uiResult == std::pair{expected[0], size_t{2}});
    for (size_t i = 0; i < workerCount; ++i) {
        if (errors[i])
            std::rethrow_exception(errors[i]);
        const size_t patternIndex = i % patterns.size();
        const auto serial = files::ReplaceContents({input}, patterns[patternIndex], cancel);
        Require(results[i] == std::pair{serial.text.utf8, serial.replacements});
        Require(results[i] == std::pair{expected[patternIndex], patternIndex == 2 ? size_t{4} : size_t{2}});
    }
}
