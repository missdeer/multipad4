#include "../plugins/GitBlame/Blame.h"
#include "FileIO.h"
#include "WinWindow.h"
#include <chrono>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <stop_token>
#include <string_view>
#include <thread>
#include <vector>

int main() {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Git blame test failed at " + std::to_string(where.line()));
    };
    std::filesystem::path directory;
    try {
        const std::string hash(40, 'a');
        const auto parsed = blame::Parse(hash +
                                         " 1 1 2\nauthor Example\nauthor-mail <a@b.test>\nauthor-time 1\nsummary "
                                         "title\twith tab\nfilename test\n\tline\n" +
                                         hash + " 2 2\n\tsecond\n");
        require(parsed.lines.size() == 2 && parsed.commits.size() == 1);
        require(parsed.commits.at(hash).summary == "title\twith tab");
        require(blame::IsHash(std::string(64, 'b')) && !blame::IsHash("--help"));
        bool rejected = false;
        try {
            blame::Parse(hash + " 1 1\nauthor Incomplete\n");
        } catch (...) {
            rejected = true;
        }
        require(rejected);
        directory =
            std::filesystem::temp_directory_path() / (L"multipad-blame-" + std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(directory);
        std::atomic<unsigned> generation{0};
        auto git = [&](const std::vector<std::wstring>& arguments)
        {
            return blame::Git(directory, arguments, generation, 0);
        };
        git({L"init", L"-q"});
        git({L"config", L"user.name", L"Blame 测试"});
        git({L"config", L"user.email", L"blame@example.test"});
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
        try {
            blame::LoadDetails(directory, "--help", generation, 0);
        } catch (...) {
            rejected = true;
        }
        require(rejected);
        require(git({L"show", L"-s", L"--format=%B", std::wstring(committed.begin(), committed.end())})
                    .find("Full commit body.") != std::string::npos);
        loaded = blame::Load(path, {"new\nfirst\nchanged\n"}, generation, 0);
        require(loaded.lines.size() == 3 && loaded.lines[1] == committed);
        require(loaded.lines[0] == std::string(40, '0') && loaded.lines[2] == std::string(40, '0'));
        require(files::Read(path).utf8 == "first\nsecond\n");
        const auto widePath = directory / L"wide.txt";
        const files::Text wideText{"first\nsecond\n", files::Encoding::Utf16LE};
        files::WriteAtomic(widePath, wideText);
        git({L"add", L"wide.txt"});
        git({L"commit", L"-qm", L"UTF-16 file"});
        for (const auto encoding : {files::Encoding::Utf16LE, files::Encoding::Utf16BE, files::Encoding::Utf16LEPlain,
                                    files::Encoding::Utf16BEPlain}) {
            rejected = false;
            try {
                blame::Load(widePath, {files::ToUtf8(L"one\nĊ two\nthree\n"), encoding}, generation, 0);
            } catch (const std::exception& e) {
                rejected = std::string_view(e.what()).find("UTF-16") != std::string_view::npos;
            }
            require(rejected);
        }
        for (const auto endings : {"first\rsecond\r", "first\r\nsecond\rthird\n"}) {
            rejected = false;
            try {
                blame::Load(path, {endings}, generation, 0);
            } catch (const std::exception& e) {
                rejected = std::string_view(e.what()).find("CR-only") != std::string_view::npos;
            }
            require(rejected);
        }
        require(blame::Load(path, {"first\r\nsecond\r\n"}, generation, 0).lines.size() == 2);
        rejected = false;
        try {
            blame::Load(directory / L"untracked.txt", {"test"}, generation, 0);
        } catch (...) {
            rejected = true;
        }
        require(rejected);
        ++generation;
        rejected = false;
        try {
            git({L"status"});
        } catch (...) {
            rejected = true;
        }
        require(rejected);
        // Verify LoadFromDisk matches Load and rejects UTF-16 and CR-only disk files.
        std::atomic<unsigned> cleanGen{0};
        auto cleanGit = [&](const std::vector<std::wstring>& arguments)
        {
            return blame::Git(directory, arguments, cleanGen, 0);
        };
        const auto diskLoaded = blame::LoadFromDisk(path, files::Encoding::Utf8, cleanGen, 0);
        const auto memLoaded = blame::Load(path, {"first\nsecond\n"}, cleanGen, 0);
        require(diskLoaded.lines == memLoaded.lines && diskLoaded.commits.size() == memLoaded.commits.size());
        for (const auto encoding : {files::Encoding::Utf16LE, files::Encoding::Utf16BE, files::Encoding::Utf16LEPlain,
                                    files::Encoding::Utf16BEPlain}) {
            rejected = false;
            try {
                blame::LoadFromDisk(widePath, encoding, cleanGen, 0);
            } catch (const std::exception& e) {
                rejected = std::string_view(e.what()).find("UTF-16") != std::string_view::npos;
            }
            require(rejected);
        }
        const auto crOnlyPath = directory / L"cronly.txt";
        files::WriteAtomic(crOnlyPath, {"one\rtwo\r"});
        cleanGit({L"add", L"--", crOnlyPath.filename().wstring()});
        cleanGit({L"commit", L"-qm", L"CR-only file"});
        rejected = false;
        try {
            blame::LoadFromDisk(crOnlyPath, files::Encoding::Utf8, cleanGen, 0);
        } catch (const std::exception& e) {
            rejected = std::string_view(e.what()).find("CR-only") != std::string_view::npos;
        }
        require(rejected);
        // Verify --contents - with UTF-8 BOM and Latin-1 encodings without leaving temp files.
        const auto bomPath = directory / L"bom.txt";
        files::WriteAtomic(bomPath, {"alpha\r\nbeta\r\n", files::Encoding::Utf8Bom});
        cleanGit({L"add", L"--", bomPath.filename().wstring()});
        cleanGit({L"commit", L"-qm", L"BOM file"});
        const auto bomBlame =
            blame::Load(bomPath, {"alpha\r\ninserted\r\nbeta\r\n", files::Encoding::Utf8Bom}, cleanGen, 0);
        require(bomBlame.lines.size() == 3 && bomBlame.lines[1] == std::string(40, '0'));
        const auto latinPath = directory / L"latin.txt";
        files::WriteAtomic(latinPath, {files::ToUtf8(L"café\n"), files::Latin1});
        cleanGit({L"add", L"--", latinPath.filename().wstring()});
        cleanGit({L"commit", L"-qm", L"Latin1 file"});
        const auto latinBlame = blame::Load(latinPath, {files::ToUtf8(L"café\nadded\n"), files::Latin1}, cleanGen, 0);
        require(latinBlame.lines.size() == 2 && latinBlame.lines[1] == std::string(40, '0'));
        // Verify large (>256 KiB) --contents - pipe draining (prevents stdin/stdout pipe deadlock).
        const auto bigPath = directory / L"big.txt";
        std::string bigText;
        bigText.reserve(320 * 1024);
        for (int i = 0; i < 8000; ++i)
            bigText += "line number " + std::to_string(i) + " payload text\n";
        files::WriteAtomic(bigPath, {bigText});
        cleanGit({L"add", L"--", bigPath.filename().wstring()});
        cleanGit({L"commit", L"-qm", L"Large file"});
        std::string bigModified = "// top\n" + bigText;
        const auto bigBlame = blame::Load(bigPath, {bigModified}, cleanGen, 0);
        require(bigBlame.lines.size() == 8001 && bigBlame.lines[0] == std::string(40, '0') &&
                bigBlame.lines[1] != std::string(40, '0'));
        const auto emptyBlame = blame::Load(bigPath, {""}, cleanGen, 0);
        require(emptyBlame.lines.empty());
        const UniqueHandle cancelEvent{CreateEventW(nullptr, TRUE, TRUE, nullptr)};
        require(cancelEvent != nullptr);
        const auto expectCancellation = [&](const std::vector<std::wstring>& arguments, std::string_view expected)
        {
            const auto start = std::chrono::steady_clock::now();
            try
            {
                blame::Git(directory, arguments, cleanGen, 0, {}, cancelEvent.get());
            }
            catch (const std::runtime_error& error)
            {
                if (error.what() != expected)
                {
                    throw;
                }
                require(WaitForSingleObject(cancelEvent.get(), 0) == WAIT_OBJECT_0);
                // Exclude both the blocking command's normal exit and Git's 15-second timeout.
                require(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
                return;
            }
            throw std::runtime_error("Git completed despite cancellation");
        };
        const std::vector<std::wstring> probe{L"rev-parse", L"--is-inside-work-tree"};
        expectCancellation(probe, "Git query cancelled");
        require(ResetEvent(cancelEvent.get()) != FALSE);
        blame::InvalidateGitCache();

        // Wait for the Git alias to start before requesting in-flight cancellation.
        const auto ready = directory / L"ready";
        require(!std::filesystem::exists(ready));
        {
            std::jthread canceller(
                [&](const std::stop_token& stop)
                {
                    while (!stop.stop_requested())
                    {
                        if (GetFileAttributesW(ready.c_str()) != INVALID_FILE_ATTRIBUTES)
                        {
                            SetEvent(cancelEvent.get());
                            return;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                });
            expectCancellation({L"-c", L"alias.block=!echo ready >ready && exec sleep 10", L"block"},
                               "Git query cancelled or timed out");
        }
        require(ResetEvent(cancelEvent.get()) != FALSE);
        require(blame::Git(directory, probe, cleanGen, 0, {}, cancelEvent.get()) == "true\n");
        std::filesystem::remove_all(directory);
        std::cout << "Git blame parser, snapshots, Unicode paths and cancellation passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        if (!directory.empty()) {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }
        return 1;
    }
}
