#pragma once
#include "../src/MainFrame.h"
#include "PluginShutdownFixture.h"

inline void RunPluginShutdownTests(MainFrame& frame, PluginShutdownState& state) {
    const auto require = [](bool value) {
        if (!value) throw std::runtime_error("Plugin shutdown lifetime regression");
    };
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));
    require(length && length < _countof(executable));
    const auto path = std::filesystem::path(executable).parent_path() / L"PluginShutdownFixture.dll";
    std::unique_ptr<std::remove_pointer_t<HMODULE>, WinDeleter<HMODULE, FreeLibrary>> library(
        LoadLibraryW(path.c_str()));
    require(library != nullptr);
    const auto install =
        reinterpret_cast<BOOL(__cdecl*)(HWND, PluginShutdownState*)>(GetProcAddress(library.get(), "Install"));
    PluginHost::Plugin plugin;
    plugin.library = library.get();
    plugin.notify = reinterpret_cast<PBENOTIFIED>(GetProcAddress(library.get(), "Notify"));
    require(install && plugin.notify);
    frame.plugins.plugins.push_back(std::move(plugin));
    library.release();
    require(install(frame, &state));
    frame.SendMessage(WM_CLOSE);
    require(!frame.IsWindow() && frame.plugins.stopped);
    require(state.shutdown == 1 && state.returnedAfterShutdown == 1);
    require(GetModuleHandleW(L"PluginShutdownFixture.dll") != nullptr);
    frame.plugins.Shutdown();
    require(state.shutdown == 1);
}
