#pragma once
#include <algorithm>
#include <chrono>
#include <fstream>
#include <numeric>
#include <stdexcept>

inline int ReferenceAutocompletePrefix(const std::vector<std::string>& items, const std::vector<int>& matrix,
    const std::string& word, bool ignoreCase, bool respectCase, bool custom) {
    auto compare = [&](int index, bool fold) {
        return fold ? _strnicmp(word.c_str(), items[matrix[index]].c_str(), word.size()) :
            strncmp(word.c_str(), items[matrix[index]].c_str(), word.size());
    };
    int location = -1, start = 0, end = static_cast<int>(matrix.size()) - 1;
    while (start <= end && location < 0) {
        int pivot = (start + end) / 2;
        const int cond = compare(pivot, ignoreCase);
        if (!cond) {
            while (pivot > start && !compare(pivot - 1, ignoreCase)) --pivot;
            location = pivot;
            if (ignoreCase && respectCase) {
                for (; pivot <= end; ++pivot) {
                    if (!compare(pivot, false)) { location = pivot; break; }
                    if (compare(pivot, true)) break;
                }
            }
        } else if (cond < 0) end = pivot - 1;
        else start = pivot + 1;
    }
    if (location >= 0 && custom) {
        for (int i = location + 1; i <= end; ++i) {
            if (compare(i, true)) break;
            if (matrix[i] < matrix[location] && !compare(i, false)) location = i;
        }
    }
    return location < 0 ? -1 : matrix[location];
}

inline void RunAutocompletePrefixTests(EditorDocument& document) {
    const auto require = [](bool condition) {
        if (!condition) throw std::runtime_error("Autocomplete prefix equivalence failed");
    };
    const auto oldOrder = document.Send(SCI_AUTOCGETORDER);
    const auto oldCase = document.Send(SCI_AUTOCGETIGNORECASE);
    const auto oldBehaviour = document.Send(SCI_AUTOCGETCASEINSENSITIVEBEHAVIOUR);
    const auto oldHide = document.Send(SCI_AUTOCGETAUTOHIDE);
    const auto oldSeparator = document.Send(SCI_AUTOCGETSEPARATOR);
    const auto oldType = document.Send(SCI_AUTOCGETTYPESEPARATOR);
    const auto oldChoose = document.Send(SCI_AUTOCGETCHOOSESINGLE);
    document.Send(SCI_AUTOCSETCHOOSESINGLE, 0);
    document.Send(SCI_AUTOCSETSEPARATOR, '|');
    document.Send(SCI_AUTOCSETTYPESEPARATOR, '?');
    document.Load({""});
    for (int order : {SC_ORDER_PRESORTED, SC_ORDER_PERFORMSORT, SC_ORDER_CUSTOM}) {
        for (bool ignore : {false, true}) for (bool respect : {false, true}) {
            std::vector<std::string> items{"prefixZ", "PrefixA", "prefixAA", "prefix", "PREFIXb", "other", "中alpha", "中beta", std::string(256, 'x')};
            auto less = [&](const auto& a, const auto& b) {
                return (ignore ? _stricmp(a.c_str(), b.c_str()) : strcmp(a.c_str(), b.c_str())) < 0;
            };
            if (order == SC_ORDER_PRESORTED) std::sort(items.begin(), items.end(), less);
            std::vector<int> matrix(items.size());
            std::iota(matrix.begin(), matrix.end(), 0);
            if (order != SC_ORDER_PRESORTED) std::sort(matrix.begin(), matrix.end(), [&](int a, int b) { return less(items[a], items[b]); });
            if (order == SC_ORDER_PERFORMSORT) {
                std::vector<std::string> sorted;
                for (int i : matrix) sorted.push_back(items[i]);
                items = std::move(sorted);
                std::iota(matrix.begin(), matrix.end(), 0);
            }
            std::string list;
            for (const auto& item : items) { if (!list.empty()) list += '|'; list += item + "?7"; }
            document.Send(SCI_AUTOCSETORDER, order);
            document.Send(SCI_AUTOCSETIGNORECASE, ignore);
            document.Send(SCI_AUTOCSETCASEINSENSITIVEBEHAVIOUR, respect ? SC_CASEINSENSITIVEBEHAVIOUR_RESPECTCASE : SC_CASEINSENSITIVEBEHAVIOUR_IGNORECASE);
            for (bool hide : {false, true}) {
                document.Send(SCI_AUTOCSETAUTOHIDE, hide);
                for (const std::string& prefix : {std::string(), std::string("p"), std::string("pre"), std::string("prefix"), std::string("prefixA"), std::string("pre"), std::string("P"), std::string("PREFIX"), std::string("中"), std::string("中a"), std::string(260, 'x'), std::string("missing")}) {
                    document.Send(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(list.c_str()));
                    document.Send(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>(prefix.c_str()));
                    const int expected = ReferenceAutocompletePrefix(items, matrix, prefix, ignore, respect, order == SC_ORDER_CUSTOM);
                    require(static_cast<bool>(document.Send(SCI_AUTOCACTIVE)) == !(hide && expected < 0));
                    require(document.Send(SCI_AUTOCGETCURRENT) == expected);
                    if (expected >= 0) {
                        std::string text(items[expected].size() + 1, '\0');
                        document.Send(SCI_AUTOCGETCURRENTTEXT, 0, reinterpret_cast<LPARAM>(text.data()));
                        text.resize(items[expected].size());
                        require(text == items[expected]);
                    }
                    document.Send(SCI_AUTOCCANCEL);
                }
            }
        }
    }
    document.Send(SCI_AUTOCSETORDER, SC_ORDER_PRESORTED);
    document.Send(SCI_AUTOCSETIGNORECASE, 0);
    document.Send(SCI_AUTOCSETAUTOHIDE, 0);
    document.Send(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(""));
    document.Send(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>("missing"));
    require(document.Send(SCI_AUTOCGETCURRENT) == -1);
    document.Send(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>("dynamic?1|replace?2"));
    document.Send(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>("rep"));
    document.Send(SCI_AUTOCCOMPLETE);
    require(document.Text() == "replace");
    document.Send(SCI_AUTOCCANCEL);
    wchar_t benchmark[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"MULTIPAD4_AUTOCOMPLETE_BENCHMARK", benchmark, MAX_PATH)) {
        std::ofstream output{std::filesystem::path(benchmark)};
        output << "count,mode,prefix,round,select_us,prepare_us\n";
        const std::string shared = "shared_prefix_abcdefghijklmnopqrstuvwxyz_";
        for (int count : {1, 10, 1000, 10000}) for (int mode = 0; mode < 3; ++mode) {
            std::string list;
            for (int i = 0; i < count; ++i) {
                char number[16];
                sprintf_s(number, "%06d", mode == 2 ? count - i - 1 : i);
                if (!list.empty()) list += '|';
                list += shared + number + "?7";
            }
            document.Send(SCI_AUTOCSETORDER, mode == 2 ? SC_ORDER_CUSTOM : SC_ORDER_PRESORTED);
            document.Send(SCI_AUTOCSETIGNORECASE, mode != 0);
            document.Send(SCI_AUTOCSETCASEINSENSITIVEBEHAVIOUR, SC_CASEINSENSITIVEBEHAVIOUR_RESPECTCASE);
            const auto preparation = std::chrono::steady_clock::now();
            document.Send(SCI_AUTOCSHOW, 0, reinterpret_cast<LPARAM>(list.c_str()));
            const double prepareUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - preparation).count();
            int prefixIndex = 0;
            for (const std::string& prefix : {std::string("shared"), shared, shared + "000001", std::string("missing")}) {
                for (int round = -3; round < 30; ++round) {
                    const auto start = std::chrono::steady_clock::now();
                    document.Send(SCI_AUTOCSELECT, 0, reinterpret_cast<LPARAM>(prefix.c_str()));
                    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
                    const bool matches = prefixIndex < 2 || (prefixIndex == 2 && count > 1);
                    require((document.Send(SCI_AUTOCGETCURRENT) >= 0) == matches);
                    if (round >= 0) output << count << ',' << mode << ',' << prefixIndex << ',' << round << ',' << us << ',' << prepareUs << '\n';
                }
                ++prefixIndex;
            }
            document.Send(SCI_AUTOCCANCEL);
        }
    }
    document.Send(SCI_AUTOCSETORDER, oldOrder);
    document.Send(SCI_AUTOCSETIGNORECASE, oldCase);
    document.Send(SCI_AUTOCSETCASEINSENSITIVEBEHAVIOUR, oldBehaviour);
    document.Send(SCI_AUTOCSETAUTOHIDE, oldHide);
    document.Send(SCI_AUTOCSETSEPARATOR, oldSeparator);
    document.Send(SCI_AUTOCSETTYPESEPARATOR, oldType);
    document.Send(SCI_AUTOCSETCHOOSESINGLE, oldChoose);
}
