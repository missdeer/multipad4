#pragma once
#include "Protocol.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <memory>
#include <thread>

namespace lsp
{
class Transport
{
    struct OutgoingMessage
    {
        Json value;
        size_t estimatedBytes = 0;
    };

    HANDLE process = nullptr, job = nullptr, input = nullptr, output = nullptr, wakeEvent = nullptr;
    std::thread reader, writer;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<OutgoingMessage> outgoing;
    std::deque<Json> incoming;
    size_t queued = 0, received = 0;
    std::atomic<bool> stopped{false};
    std::string failure;
    std::function<void()> onWake;
    void Fail(const char* message);
    struct Async;
    std::unique_ptr<Async> async;
    struct Retirement;
    std::unique_ptr<Retirement> retirement;
    void Notify();
    void Receive(Decoder& decoder, const char* bytes, DWORD count);

  public:
    Transport(const std::wstring& command, const std::filesystem::path& root,
              const std::filesystem::path& stderrFile = {}, std::function<void()> wakeCallback = {});
    ~Transport();
    static void Retire(std::unique_ptr<Transport> transport) noexcept;
    void Send(Json value);
    std::deque<Json> Poll();
    std::string Error();
    HANDLE EventHandle() const noexcept
    {
        return wakeEvent;
    }
};
} // namespace lsp
