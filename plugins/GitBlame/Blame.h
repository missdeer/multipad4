#pragma once
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
namespace files {
struct Text;
}

namespace blame {
struct Commit {
    std::string hash, author, mail, summary;
    long long time = 0;
};
struct Data {
    std::map<std::string, Commit> commits;
    std::vector<std::string> lines;
};
Data Parse(std::string_view text);
struct Details {
    std::string date, message, stats;
};
Details LoadDetails(const std::filesystem::path& directory, const std::string& hash,
                    const std::atomic<unsigned>& generation, unsigned expected);
bool IsHash(std::string_view hash);
// No shell, bounded output and runtime; cancellation also terminates Git.
std::string Git(const std::filesystem::path& directory, const std::vector<std::wstring>& arguments,
                const std::atomic<unsigned>& generation, unsigned expected);
Data Load(const std::filesystem::path& path, const files::Text& contents, const std::atomic<unsigned>& generation,
          unsigned expected);
} // namespace blame
