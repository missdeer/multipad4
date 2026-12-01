#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Included only in the generated, explicitly instrumented Scintilla test variant.
namespace autocompleteMetrics {
inline size_t reads = 0, copies = 0, ownedValues = 0;
inline bool active = false;
inline std::string Value(const Scintilla::Internal::ListBox& list, int index) {
    std::string value = list.GetValue(index);
    if (active) { ++reads; copies += value.size(); ++ownedValues; }
    return value;
}
inline std::string_view View(const Scintilla::Internal::ListBox& list, int index) noexcept {
    if (active) ++reads;
    return list.GetValueView(index);
}
struct Scope {
    Scintilla::Internal::ListBox& list;
    size_t length;
    int count;
    Scope(Scintilla::Internal::ListBox& list_, const char* word) : list(list_), length(strlen(word)), count(list.Length()) {
        reads = copies = ownedValues = 0;
        active = true;
    }
    ~Scope() {
        active = false;
        if (const char* path = std::getenv("MULTIPAD4_AUTOCOMPLETE_PROBES")) {
            FILE* output = std::fopen(path, "a");
            if (output) {
                std::fprintf(output, "%d,%zu,%d,%zu,%zu,%zu\n", count, length, list.GetSelection(), reads, copies, ownedValues);
                std::fclose(output);
            }
        }
    }
};
}
