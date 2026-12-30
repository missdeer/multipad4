#pragma once
#include "../src/win32/MainFrame.h"
#include "PluginShutdownFixture.h"

inline LRESULT CALLBACK CountPluginWindowDestruction(HWND window, UINT message, WPARAM w, LPARAM l,
                                                     UINT_PTR dialogOwner, DWORD_PTR data)
{
    if (message == WM_DESTROY)
    {
        ++*reinterpret_cast<LONG*>(data);
        if (dialogOwner)
        {
            SendMessageW(reinterpret_cast<HWND>(dialogOwner), NPPM_MODELESSDIALOG, MODELESSDIALOGREMOVE,
                         reinterpret_cast<LPARAM>(window));
        }
    }
    return DefSubclassProc(window, message, w, l);
}

inline void RunPluginShutdownTests(MainFrame& frame, PluginShutdownState& state)
{
    const auto require = [](bool value)
    {
        if (!value)
        {
            throw std::runtime_error("Plugin shutdown lifetime regression");
        }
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
    plugin.notify = reinterpret_cast<PBENOTIFIED>(GetProcAddress(library.get(), "Notify"));
    PluginHost::Plugin observer;
    observer.notify = reinterpret_cast<PBENOTIFIED>(GetProcAddress(library.get(), "Observe"));
    require(install && plugin.notify && observer.notify);
    auto& host = frame.plugins;
    auto child = [&frame]()
    {
        return CreateWindowW(L"STATIC", L"", WS_CHILD, 0, 0, 0, 0, frame, nullptr, GetModuleHandleW(nullptr), nullptr);
    };
    tTbData pane{};
    pane.hClient = child();
    pane.pszName = L"Shutdown test";
    require(host.Message(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&pane)) != 0);
    auto track = [&require](HWND window, LONG& count, HWND dialogOwner = nullptr)
    {
        require(SetWindowSubclass(window, CountPluginWindowDestruction, reinterpret_cast<UINT_PTR>(dialogOwner),
                                  reinterpret_cast<DWORD_PTR>(&count)) != FALSE);
    };
    track(*host.panes.front(), state.paneDestroyed);
    // With three dialogs, erasing the first during a range-for can skip the middle one.
    for (LONG i = 0; i < PluginShutdownState::dialogCount; ++i)
    {
        const HWND dialog = child();
        require(host.Message(NPPM_MODELESSDIALOG, MODELESSDIALOGADD, reinterpret_cast<LPARAM>(dialog)) != 0);
        track(dialog, state.dialogDestroyed, frame);
    }
    const HWND removable = child();
    require(host.Message(NPPM_MODELESSDIALOG, MODELESSDIALOGADD, reinterpret_cast<LPARAM>(removable)) != 0);
    track(host.proxy, state.proxyDestroyed);
    track(host.secondProxy, state.secondProxyDestroyed);

    host.plugins.reserve(host.plugins.size() + 2);
    state.host = &host;
    state.reenter = [](PluginHost& plugins)
    {
        plugins.Shutdown();
        if (plugins.panes.empty() || plugins.modeless.size() != PluginShutdownState::dialogCount + 1 ||
            !IsWindow(plugins.proxy) || !IsWindow(plugins.secondProxy))
        {
            return false;
        }
        tTbData data{};
        data.hClient = plugins.modeless.back();
        data.pszName = L"Late pane";
        int id = -1;
        return plugins.Message(NPPM_GETNPPVERSION, 0, 0) != 0 &&
               plugins.Message(NPPM_MODELESSDIALOG, MODELESSDIALOGREMOVE, reinterpret_cast<LPARAM>(data.hClient)) &&
               plugins.modeless.size() == PluginShutdownState::dialogCount &&
               !plugins.Message(NPPM_MENUCOMMAND, 0, 41001) &&
               !plugins.Message(NPPM_DMMREGASDCKDLG, 0, reinterpret_cast<LPARAM>(&data)) &&
               !plugins.Message(NPPM_MODELESSDIALOG, MODELESSDIALOGADD, reinterpret_cast<LPARAM>(data.hClient)) &&
               !plugins.Message(NPPM_CREATESCINTILLAHANDLE, 0, 0) &&
               !plugins.Message(NPPM_ALLOCATECMDID, 1, reinterpret_cast<LPARAM>(&id)) && id == 0;
    };
    require(install(frame, &state));
    host.plugins.push_back(std::move(plugin));
    host.plugins.back().library = library.release();
    host.plugins.push_back(std::move(observer));
    frame.SendMessage(WM_CLOSE);
    require(!frame.IsWindow() && host.stopped);
    if (state.shutdown != 1 || state.observerShutdown != 1)
    {
        throw std::runtime_error("Expected exactly one shutdown per plugin, got " + std::to_string(state.shutdown) +
                                 " and " + std::to_string(state.observerShutdown));
    }
    require(state.returnedAfterShutdown == 1);
    require(state.nestedShutdownPassed);
    require(state.cleanedBeforeFrameDestroy);
    require(GetModuleHandleW(L"PluginShutdownFixture.dll") != nullptr);
    host.Shutdown();
    require(state.shutdown == 1 && state.observerShutdown == 1);
    require(state.paneDestroyed == 1 && state.dialogDestroyed == PluginShutdownState::dialogCount &&
            state.proxyDestroyed == 1 && state.secondProxyDestroyed == 1);
    require(host.panes.empty() && host.modeless.empty());
}
