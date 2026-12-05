#pragma once
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tlhelp32.h>
#include <vector>

namespace baseline {
struct Resources {
    double cpuMs = 0, observerCpuMs = 0;
    SIZE_T privateBytes = 0, workingSet = 0;
    DWORD threads = 0;
    long long contextSwitches = -1;
};
class MemorySampler {
    std::jthread worker;

  public:
    std::atomic<SIZE_T> privateBytes{0}, workingSet{0};
    std::atomic<size_t> samples{0};
    MemorySampler() {
        worker = std::jthread([this](const std::stop_token& stop) {
            while (!stop.stop_requested()) {
                PROCESS_MEMORY_COUNTERS_EX memory{};
                memory.cb = sizeof(memory);
                if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                         sizeof(memory))) {
                    privateBytes.store((std::max)(privateBytes.load(), memory.PrivateUsage));
                    workingSet.store((std::max)(workingSet.load(), memory.WorkingSetSize));
                    ++samples;
                }
                Sleep(1);
            }
        });
    }
    ~MemorySampler() { Stop(); }
    void Stop() {
        worker.request_stop();
        if (worker.joinable())
            worker.join();
    }
};
class ResourceCounter {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER ids = nullptr, switches = nullptr, threadIds = nullptr;
    std::map<DWORD, HANDLE> processes;
    std::map<std::pair<DWORD, DWORD>, unsigned long long> seen;
    unsigned long long cumulativeSwitches = 0;
    static void Check(PDH_STATUS status) {
        if (status != ERROR_SUCCESS)
            throw std::runtime_error("PDH baseline counter unavailable");
    }
    static std::map<std::wstring, LONGLONG> Values(PDH_HCOUNTER counter) {
        DWORD bytes = 0, count = 0;
        const auto status = PdhGetRawCounterArrayW(counter, &bytes, &count, nullptr);
        if (status != PDH_MORE_DATA)
            Check(status);
        std::vector<PDH_RAW_COUNTER_ITEM_W> buffer((bytes + sizeof(PDH_RAW_COUNTER_ITEM_W) - 1) /
                                                   sizeof(PDH_RAW_COUNTER_ITEM_W));
        Check(PdhGetRawCounterArrayW(counter, &bytes, &count, buffer.data()));
        std::map<std::wstring, LONGLONG> result;
        for (DWORD i = 0; i < count; ++i) {
            const auto& item = buffer[i];
            if (item.RawValue.CStatus == PDH_CSTATUS_VALID_DATA || item.RawValue.CStatus == PDH_CSTATUS_NEW_DATA)
                result.emplace(item.szName, item.RawValue.FirstValue);
        }
        return result;
    }

  public:
    ResourceCounter() {
        Check(PdhOpenQueryW(nullptr, 0, &query));
        try {
            Check(PdhAddEnglishCounterW(query, L"\\Thread(*)\\ID Process", 0, &ids));
            Check(PdhAddEnglishCounterW(query, L"\\Thread(*)\\ID Thread", 0, &threadIds));
            Check(PdhAddEnglishCounterW(query, L"\\Thread(*)\\Context Switches/sec", 0, &switches));
        } catch (...) {
            PdhCloseQuery(query);
            throw;
        }
    }
    ~ResourceCounter() {
        for (const auto& [id, handle] : processes) {
            (void)id;
            CloseHandle(handle);
        }
        PdhCloseQuery(query);
    }
    ResourceCounter(const ResourceCounter&) = delete;
    ResourceCounter& operator=(const ResourceCounter&) = delete;
    static double CpuMilliseconds(HANDLE process) {
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
            throw std::runtime_error("CPU counter failed");
        auto ticks = [](FILETIME t) {
            return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
        };
        return (ticks(kernel) + ticks(user)) / 10000.0;
    }
    Resources Sample(bool collectContextSwitches = false) {
        const auto observerStart = CpuMilliseconds(GetCurrentProcess());
        double observerAtCensus = observerStart;
        const DWORD root = GetCurrentProcessId();
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Baseline census failed");
        struct SnapshotOwner {
            HANDLE value;
            ~SnapshotOwner() { CloseHandle(value); }
        } snapshotOwner{snapshot};
        PROCESSENTRY32W process{};
        process.dwSize = sizeof(process);
        if (Process32FirstW(snapshot, &process))
            do {
                if (process.th32ParentProcessID == root && !processes.contains(process.th32ProcessID)) {
                    HANDLE handle =
                        OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, process.th32ProcessID);
                    if (handle) {
                        try {
                            processes.emplace(process.th32ProcessID, handle);
                        } catch (...) {
                            CloseHandle(handle);
                            throw;
                        }
                    }
                }
            } while (Process32NextW(snapshot, &process));
        Resources result;
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        if (Thread32First(snapshot, &entry))
            do {
                if (entry.th32OwnerProcessID == root || processes.contains(entry.th32OwnerProcessID))
                    ++result.threads;
            } while (Thread32Next(snapshot, &entry));
        auto addProcess = [&](HANDLE handle) {
            FILETIME created{}, exited{}, kernel{}, user{};
            if (!GetProcessTimes(handle, &created, &exited, &kernel, &user))
                throw std::runtime_error("Baseline CPU sample failed");
            auto ticks = [](FILETIME t) {
                return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
            };
            result.cpuMs += (ticks(kernel) + ticks(user)) / 10000.0;
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            DWORD exitCode = 0;
            if (GetExitCodeProcess(handle, &exitCode) && exitCode == STILL_ACTIVE &&
                GetProcessMemoryInfo(handle, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
                result.privateBytes += memory.PrivateUsage;
                result.workingSet += memory.WorkingSetSize;
            }
        };
        observerAtCensus = CpuMilliseconds(GetCurrentProcess());
        addProcess(GetCurrentProcess());
        for (const auto& [id, handle] : processes) {
            (void)id;
            addProcess(handle);
        }
        if (collectContextSwitches) {
            Check(PdhCollectQueryData(query));
            const auto processIds = Values(ids), threadValues = Values(threadIds), counts = Values(switches);
            for (const auto& [name, id] : processIds) {
                if (id != root && !processes.contains(static_cast<DWORD>(id)))
                    continue;
                if (!counts.contains(name) || !threadValues.contains(name))
                    continue;
                const auto key = std::pair{static_cast<DWORD>(id), static_cast<DWORD>(threadValues.at(name))};
                const auto value = static_cast<unsigned long long>(counts.at(name));
                auto [at, fresh] = seen.emplace(key, value);
                if (!fresh && value >= at->second)
                    cumulativeSwitches += value - at->second;
                at->second = value;
            }
            result.contextSwitches = cumulativeSwitches;
        }
        const auto observerEnd = CpuMilliseconds(GetCurrentProcess());
        result.cpuMs += observerEnd - observerAtCensus;
        result.observerCpuMs = observerEnd - observerStart;
        return result;
    }
};
inline double CpuDelta(const Resources& before, const Resources& after) {
    return (std::max)(0.0, after.cpuMs - before.cpuMs - after.observerCpuMs);
}
} // namespace baseline
