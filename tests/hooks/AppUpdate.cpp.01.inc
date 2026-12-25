void TestAppUpdate(const fs::path& scratch)
{
    const auto require = [](bool ok)
    {
        if (!ok)
        {
            throw std::runtime_error("App update check failed.");
        }
    };
    const auto expectedRelease = [](std::string_view json, Version current, std::string_view name)
    {
        const auto selected = SelectRelease(json, current, name);
        if (!selected)
        {
            throw std::runtime_error("Expected a newer release.");
        }
        return *selected;
    };
    // tools/rehearse_upgrade.ps1 supplies the HTTPS responses. Never launch a fixture from the test host.
    const auto metadata = scratch / L"latest.json";
    if (ExistingFile(metadata))
    {
        const auto install = scratch / L"install";
        const auto zip = scratch / L"download.zip";
        const auto assetPath = scratch / L"asset.txt";
        require(fs::file_size(metadata) <= 1024 * 1024 && fs::file_size(zip) <= 64 * 1024 * 1024 &&
                fs::file_size(assetPath) <= 255);
        const bool installed = packages::DirectoryExists(install);
        const auto current = installed ? FileVersion(install / AppFilename) : Version{};
        const auto release = expectedRelease(files::Read(metadata).utf8, current, files::Read(assetPath).utf8);
        if (installed)
        {
            files::MappedFile download(zip);
            auto staged = StageUpdate(release, install / AppFilename, download.Read(0, download.Size()));
            staged->handedOff = true;
        }
        else
        {
            require(!packages::DirectoryExists(scratch / L"contents"));
            const auto contents = packages::VerifyAndExtractZip(zip, release.hash, scratch);
            require(FileVersion(contents / AppFilename) == ReleaseVersion(files::ToUtf8(release.tag)));
        }
        return;
    }
    const auto rejected = [&require](auto action)
    {
        try
        {
            action();
        }
        catch (const std::runtime_error&)
        {
            return;
        }
        require(false);
    };
    AppUpdater disabled;
    disabled.Check(true);
    require(!disabled.Busy());
    std::promise<void> resume;
    std::promise<void> finished;
    auto completion = finished.get_future();
    {
        auto request = StartBackgroundRequest(
            [gate = resume.get_future(), finished = std::move(finished)]() mutable
            {
                gate.get();
                finished.set_value();
            });
        require(request.wait_for(NoWait) == std::future_status::timeout);
    }
    resume.set_value();
    completion.get();

    const auto exe = ExecutablePath();
    constexpr auto general = "multipad4-x64.zip";
    constexpr auto intel = "multipad4-x64-intel.zip";
    nlohmann::json fixture{{"draft", false}, {"prerelease", false}, {"tag_name", "v0.10"}};
    auto& assets = fixture["assets"];
    const auto add = [&assets](const std::string& name, char digest)
    {
        assets.push_back({{"name", name},
                          {"state", "uploaded"},
                          {"browser_download_url", std::string(ReleaseDownload) + "v0.10/" + name},
                          {"digest", "sha256:" + std::string(64, digest)}});
    };
    add(general, 'a');
    add(intel, 'b');
    for (std::string_view tool :
         {"msvc", "clang-cl", "oneapi", "mingw64", "mingw64-clang", "ucrt64", "ucrt64-clang", "clang64"})
    {
        for (const auto isa : {"SSE4.2", "AVX2", "AVX512"})
        {
            add("multipad4-" + std::string(tool) + "-x64-" + isa + ".zip", tool == "oneapi" ? 'b' : 'a');
        }
    }
    const auto latest = fixture.dump();
    require(assets.size() == 26);
    for (const auto& asset : assets)
    {
        const auto name = asset.at("name").get<std::string>();
        const auto selected = expectedRelease(latest, {0, 6, 0}, name);
        const auto channel = name.starts_with("multipad4-oneapi-") || name == intel ? intel : general;
        const auto next = expectedRelease(latest, {0, 9, 0}, channel);
        require(selected.tag == L"v0.10" && selected.hash == next.hash &&
                selected.url.ends_with(files::FromUtf8(name)));
    }
    require(!SelectRelease(latest, {0, 10, 0}, general));
    require(!SelectRelease(latest, {1, 0, 0}, intel));
    for (const auto flag : {"draft", "prerelease"})
    {
        fixture[flag] = true;
        require(!SelectRelease(fixture.dump(), {0, 9, 0}, general));
        fixture[flag] = false;
    }
    const auto invalid = [&]
    {
        rejected(
            [&]
            {
                SelectRelease(fixture.dump(), {0, 9, 0}, general);
            });
    };
    fixture["tag_name"] = "v0.10.65536";
    invalid();
    fixture["tag_name"] = "v0.10";
    const auto originalAsset = assets.at(0);
    assets.at(0)["digest"] = "sha256:" + std::string(64, 'z');
    invalid();
    assets.at(0) = originalAsset;
    assets.at(0)["browser_download_url"] = assets.at(1).at("browser_download_url");
    invalid();
    assets.erase(0);
    invalid();
    fs::create_directories(scratch);
    auto update = std::make_unique<StagedAppUpdate>();
    update->directory = packages::NewDirectory(scratch, StagePrefix);
    const auto root = update->directory / L"install";
    const auto stage = update->directory / L"staging";
    const auto contents = stage / L"contents";
    fs::create_directories(root);
    fs::create_directories(contents / L"config");
    fs::create_directories(contents / L"plugins" / L"Base64");
    fs::create_directories(root / L"plugins" / L"disabled" / L"Base64");
    const auto external = root / L"plugins" / L"External";
    fs::create_directories(external);
    std::ofstream(external / L"External.dll") << "third-party";
    std::ofstream(root / L"libstdc++-6.dll") << "legacy";
    std::ofstream(root / L"libmmd.dll") << "old";
    std::ofstream(contents / L"libmmd.dll") << "new";
    fs::copy_file(exe, root / AppFilename);
    fs::copy_file(exe, contents / AppFilename);
    fs::copy_file(exe.parent_path() / RegistryHelperFilename, contents / RegistryHelperFilename);
    std::ofstream(root / L"user.ini") << "settings";
    std::ofstream(contents / L"config" / L"default.xml") << "defaults";
    std::ofstream(contents / L"plugins" / L"Base64" / L"Base64.dll") << "bundled plugin";
    bool keepStaging = false;
    rejected(
        [&]
        {
            StageUpdate(expectedRelease(latest, {0, 9, 0}, general), root / AppFilename, "corrupt");
        });
    std::ofstream(contents / L"Highway.License.txt") << "unexpected root file";
    rejected(
        [&]
        {
            ApplyUpdate(root, stage, keepStaging);
        });
    require(fs::remove(contents / L"Highway.License.txt") && !fs::exists(root / RegistryHelperFilename));
    ApplyUpdate(root, stage, keepStaging);
    require(files::Read(external / L"External.dll").utf8 == "third-party");
    require(files::Read(root / L"libstdc++-6.dll").utf8 == "legacy");
    require(files::Read(root / L"libmmd.dll").utf8 == "new");
    require(fs::exists(root / L"config" / L"default.xml") && fs::exists(root / L"user.ini"));
    require(fs::exists(root / RegistryHelperFilename));
    require(fs::exists(root / L"plugins" / L"disabled" / L"Base64" / L"Base64.dll"));
    require(!fs::exists(root / L"plugins" / L"Base64") && !keepStaging);

    const auto original = root / L"user.ini";
    const auto replacement = stage / L"replacement";
    const auto backup = stage / L"user-backup";
    std::ofstream(replacement) << "replacement";
    std::vector<packages::FileMove> moves{{original, replacement, backup}, {root / L"missing", stage / L"missing", {}}};
    rejected(
        [&]
        {
            packages::CommitMoves(moves, stage, keepStaging);
        });
    std::string settings;
    std::ifstream(original) >> settings;
    require(settings == "settings" && fs::exists(replacement) && !fs::exists(backup) && !keepStaging);

    StagedAppUpdate restartStage;
    restartStage.directory = packages::NewDirectory(exe.parent_path(), StagePrefix);
    const auto pid = std::to_wstring(GetCurrentProcessId());
    const auto marker = pid + L" " + restartStage.directory.filename().native();
    require(SetEnvironmentVariableW(CleanupVariable, marker.c_str()) != FALSE);
    const auto restart = TakeAppUpdateRestart();
    require(restart && restart->directory == restartStage.directory && restart->workerPid == pid);
    require(!TakeAppUpdateRestart());
}
