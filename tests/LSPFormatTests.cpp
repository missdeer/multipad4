#include "../plugins/LSPClient/Plugin.cpp" // NOLINT(bugprone-suspicious-include): exercise private format and wake handling.

namespace
{
void Serve(std::wstring_view scenario)
{
    std::string burst;
    if (scenario != L"empty")
    {
        burst += Frame({{"jsonrpc", "2.0"}, {"id", 99}, {"result", nullptr}});
        burst += Frame({{"jsonrpc", "2.0"}, {"method", "window/logMessage"}, {"params", {{"message", "deferred"}}}});
    }
    if (scenario == L"receive")
    {
        burst += Frame({{"jsonrpc", "2.0"}, {"id", "bad"}, {"method", "workspace/configuration"}});
    }
    else if (scenario != L"timeout")
    {
        auto edits = Json::array();
        if (scenario == L"result")
        {
            edits.push_back(Json::object());
        }
        burst += Frame({{"jsonrpc", "2.0"}, {"id", nextRequest}, {"result", edits}});
    }
    DWORD written = 0;
    if (WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), burst.data(), static_cast<DWORD>(burst.size()), &written, nullptr) &&
        written == burst.size())
    {
        Sleep(INFINITE);
    }
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring_view(argv[2]) == L"--server")
    {
        Serve(argv[1]);
        return 1;
    }
    if (argc != 2)
    {
        return 1;
    }
    const std::wstring_view scenario = argv[1];
    instance = GetModuleHandleW(nullptr);
    setInfo({});
    if (!timerWindow)
    {
        return 1;
    }
    enabled = true;
    auto& session = sessions[L"test"];
    session = std::make_unique<Session>();
    session->ready = true;
    session->capabilities = {{"documentFormattingProvider", true}};
    // No transport callback: only FormatBeforeSave can post the wake under test.
    session->transport =
        std::make_unique<Transport>(Quote(argv[0]) + L" " + argv[1] + L" --server", fs::current_path());
    if (WaitForSingleObject(session->transport->EventHandle(), 5000) != WAIT_OBJECT_0)
    {
        return 1;
    }
    Document doc;
    doc.session = session.get();
    doc.opened = true;
    doc.dirty = false;
    bool threw = false;
    const auto start = GetTickCount64();
    try
    {
        FormatBeforeSave(doc);
    }
    catch (const Json::out_of_range&)
    {
        threw = true;
    }
    const auto elapsed = GetTickCount64() - start;
    MSG msg{};
    const bool posted = PeekMessageW(&msg, timerWindow, TransportWakeMessage, TransportWakeMessage, PM_REMOVE) != FALSE;
    const bool deferred = scenario != L"empty";
    const bool queued = session->deferred.size() == (deferred ? 2u : 0u);
    if (posted)
    {
        DispatchMessageW(&msg);
    }
    // Allow clock granularity at the one-second deadline and leave the upper bound to CTest.
    const bool passed = threw == (scenario == L"receive" || scenario == L"result") &&
                        (scenario != L"timeout" || elapsed >= 950) && posted == deferred && queued &&
                        session->deferred.empty() && (lastError == "deferred") == deferred && !session->failed;
    if (!passed)
    {
        fprintf(stderr, "threw=%d elapsed=%llu queued=%d posted=%d remaining=%zu message=%s\n", threw, elapsed, queued,
                posted, session->deferred.size(), lastError.c_str());
    }
    session->transport.reset();
    DestroyWindow(timerWindow);
    return passed ? 0 : 1;
}
