#include "../plugins/GitBlame/Blame.h"
#include "FileIO.h"
#include <iostream>
#include <source_location>

int main() {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Git blame test failed at " + std::to_string(where.line()));
    };
    std::filesystem::path directory;
    try {
        const std::string hash(40, 'a');
        const auto parsed = blame::Parse(hash + " 1 1 2\nauthor Example\nauthor-mail <a@b.test>\nauthor-time 1\nsummary title\twith tab\nfilename test\n\tline\n" +
            hash + " 2 2\n\tsecond\n");
        require(parsed.lines.size() == 2 && parsed.commits.size() == 1);
        require(parsed.commits.at(hash).summary == "title\twith tab");
        require(blame::IsHash(std::string(64, 'b')) && !blame::IsHash("--help"));
        bool rejected = false;
        try { blame::Parse(hash + " 1 1\nauthor Incomplete\n"); } catch (...) { rejected = true; }
        require(rejected);
        directory = std::filesystem::temp_directory_path() / (L"multipad-blame-" + std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(directory);
        std::atomic<unsigned> generation{0};
        auto git = [&](std::vector<std::wstring> arguments) { return blame::Git(directory, arguments, generation, 0); };
        git({L"init", L"-q"});
        git({L"config", L"user.name", L"Blame 测试"}); git({L"config", L"user.email", L"blame@example.test"});
        git({L"config", L"commit.gpgsign", L"false"});
        const auto path = directory / L"文件 with spaces.txt";
        files::WriteAtomic(path, {"first\nsecond\n"});
        git({L"add", L"--", path.filename().wstring()});
        git({L"commit", L"-qm", L"Subject\n\nFull commit body."});
        auto loaded = blame::Load(path, {"first\nsecond\n"}, generation, 0);
        require(loaded.lines.size() == 2 && loaded.commits.size() == 1);
        const auto committed = loaded.lines[0];
        require(loaded.commits.at(committed).author == files::ToUtf8(L"Blame 测试"));
        const auto details = blame::LoadDetails(directory, committed, generation, 0);
        require(details.date.find('+') != std::string::npos || details.date.find('-') != std::string::npos);
        require(details.message == "Subject\n\nFull commit body.");
        require(details.stats.find("2\t0\t" + files::ToUtf8(path.filename().wstring())) != std::string::npos);
        rejected = false;
        try { blame::LoadDetails(directory, "--help", generation, 0); } catch (...) { rejected = true; }
        require(rejected);
        require(git({L"show", L"-s", L"--format=%B", std::wstring(committed.begin(), committed.end())}).find("Full commit body.") != std::string::npos);
        loaded = blame::Load(path, {"new\nfirst\nchanged\n"}, generation, 0);
        require(loaded.lines.size() == 3 && loaded.lines[1] == committed);
        require(loaded.lines[0] == std::string(40, '0') && loaded.lines[2] == std::string(40, '0'));
        require(files::Read(path).utf8 == "first\nsecond\n");
        const auto widePath = directory / L"wide.txt";
        const files::Text wideText{"first\nsecond\n", files::Encoding::Utf16LE};
        files::WriteAtomic(widePath, wideText);
        git({L"add", L"wide.txt"}); git({L"commit", L"-qm", L"UTF-16 file"});
        for (const auto encoding : {files::Encoding::Utf16LE, files::Encoding::Utf16BE,
                                   files::Encoding::Utf16LEPlain, files::Encoding::Utf16BEPlain}) {
            rejected = false;
            try { blame::Load(widePath, {files::ToUtf8(L"one\nĊ two\nthree\n"), encoding}, generation, 0); }
            catch (const std::exception& e) { rejected = std::string_view(e.what()).find("UTF-16") != std::string_view::npos; }
            require(rejected);
        }
        for (const auto endings : {"first\rsecond\r", "first\r\nsecond\rthird\n"}) {
            rejected = false;
            try { blame::Load(path, {endings}, generation, 0); }
            catch (const std::exception& e) { rejected = std::string_view(e.what()).find("CR-only") != std::string_view::npos; }
            require(rejected);
        }
        require(blame::Load(path, {"first\r\nsecond\r\n"}, generation, 0).lines.size() == 2);
        rejected = false;
        try { blame::Load(directory / L"untracked.txt", {"test"}, generation, 0); } catch (...) { rejected = true; }
        require(rejected);
        ++generation; rejected = false;
        try { git({L"status"}); } catch (...) { rejected = true; }
        require(rejected);
        std::filesystem::remove_all(directory);
        std::cout << "Git blame parser, snapshots, Unicode paths and cancellation passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        if (!directory.empty()) { std::error_code error; std::filesystem::remove_all(directory, error); }
        return 1;
    }
}
