#include "MatepathPane.h"
#include "MenuStrings.h"
#include "../DockPaneState.h"
#include <memory>

namespace
{
HINSTANCE instance = nullptr;
NppData host;
std::unique_ptr<MatepathPane> pane;
std::wstring configPath;
bool initialized = false;
bool testMode = false;
std::wstring Read(const ini::IniDocument& doc, const wchar_t* key, const wchar_t* fallback = L"")
{
    if (testMode)
    {
        return fallback;
    }
    return doc.GetRaw(L"Matepath", key, fallback);
}
void Start()
{
    if (pane || !initialized)
    {
        return;
    }
    configPath = pluginLayout::ConfigPath(host._nppHandle, L"Matepath.ini").wstring();
    testMode = configPath.empty();
    ini::IniDocument doc;
    if (!testMode)
    {
        ini::IniDocument::LoadFromFile(configPath, doc);
    }
    pane = std::make_unique<MatepathPane>();
    pane->CreatePane(host._nppHandle, instance);
    if (!pane->IsWindow())
    {
        pane.reset();
        return;
    }
    pane->fileSpec = Read(doc, L"Filter", L"*.*");
    if (pane->fileSpec.empty() || pane->fileSpec.size() > 126)
    {
        pane->fileSpec = L"*.*";
    }
    SetWindowTextW(pane->pattern, pane->fileSpec.c_str());
    pane->showHidden = Read(doc, L"Hidden") == L"1";
    pane->reverse = Read(doc, L"Reverse") == L"1";
    const auto sort = Read(doc, L"Sort", L"0");
    if (sort.size() == 1 && sort[0] >= L'0' && sort[0] <= L'3')
    {
        pane->sort = sort[0] - L'0';
    }
    const auto folder = Read(doc, L"Directory");
    if (folder.empty() || !pane->Navigate(folder))
    {
        pane->RefreshItems();
    }
    const auto layout = Read(doc, L"DockLayout");
    if (!pluginLayout::RestoreFromValue(layout, *pane, host._nppHandle, pane->visible))
    {
        const auto side = Read(doc, L"Side", L"1");
        const auto dockSide = side.size() == 1 && side[0] >= L'0' && side[0] <= L'3'
                                  ? static_cast<DockSide>(side[0] - L'0')
                                  : DockSide::Right;
        pane->SetSide(dockSide, Read(doc, L"Visible", L"1") != L"0");
    }
    else
    {
        pane->side = pane->CurrentSide();
        pane->Layout();
    }
}
void Stop()
{
    if (pane)
    {
        if (!testMode)
        {
            ini::PendingChanges changes;
            changes.SetRaw(L"Matepath", L"DockLayout", pluginLayout::FormatLayout(*pane, pane->visible));
            changes.SetRaw(L"Matepath", L"Directory", pane->directory.wstring());
            changes.SetRaw(L"Matepath", L"Filter", pane->fileSpec);
            changes.SetRaw(L"Matepath", L"Hidden", pane->showHidden ? L"1" : L"0");
            changes.SetRaw(L"Matepath", L"Reverse", pane->reverse ? L"1" : L"0");
            changes.SetRaw(L"Matepath", L"Sort", std::to_wstring(pane->sort));
            changes.SetRaw(L"Matepath", L"Side", std::to_wstring(static_cast<int>(pane->CurrentSide())));
            changes.SetRaw(L"Matepath", L"Visible", pane->visible ? L"1" : L"0");
            ini::IniStore::CommitMutations(configPath, changes);
        }
        pane->DestroyPane();
        pane.reset();
    }
    if (initialized)
    {
        UnregisterClassW(L"MultiPad4.MatepathPane", instance);
        initialized = false;
    }
}
void Toggle()
{
    Start();
    if (pane)
    {
        pane->Toggle();
    }
}
void Follow()
{
    Start();
    if (pane)
    {
        pane->FollowActive();
    }
}
FuncItem commands[]{{{}, Toggle}, {{}, Follow}};
} // namespace
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        instance = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
extern "C" __declspec(dllexport) BOOL isUnicode()
{
    return TRUE;
}
extern "C" __declspec(dllexport) const wchar_t* getName()
{
    return L"Matepath";
}
extern "C" __declspec(dllexport) void setInfo(NppData data)
{
    host = data;
    initialized = instance != nullptr;
}
extern "C" __declspec(dllexport) FuncItem* getFuncsArray(int* count)
{
    constexpr UINT labels[]{IDS_FILE_BROWSER, IDS_FOLLOW_DOCUMENT};
    static_assert(_countof(labels) == _countof(commands));
    for (size_t index = 0; index < _countof(commands); ++index)
    {
        auto& label = commands[index]._itemName;
        LoadStringW(instance, labels[index], label, _countof(label));
    }
    *count = _countof(commands);
    return commands;
}
extern "C" __declspec(dllexport) void beNotified(SCNotification* notification)
{
    if (notification->nmhdr.code == NPPN_READY)
    {
        Start();
    }
    else if (notification->nmhdr.code == NPPN_SHUTDOWN)
    {
        Stop();
    }
}
extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM)
{
    return TRUE;
}
extern "C" __declspec(dllexport) BOOL multipadPreTranslateMessage(MSG* message)
{
    return pane && pane->IsWindow() ? pane->PreTranslateMessage(message) : FALSE;
}

extern "C" __declspec(dllexport) BOOL multipadSupportsFastView()
{
    return TRUE;
}
