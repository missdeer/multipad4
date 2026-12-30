#ifdef MULTIPAD4_APPEND_TEST
#include "../../tests/hooks/LazyDocument.cpp.02.inc"
#endif
using JournalHandle = HANDLE;
const JournalHandle NoReader = INVALID_HANDLE_VALUE;
class Journal
{
    HANDLE file = INVALID_HANDLE_VALUE;
    Position size = 0, persisted = 0;
    std::array<char, AppendBlockBytes> pending{};
    size_t used = 0;
    std::mutex mutex;
    void Persist(std::string_view bytes)
    {
        LARGE_INTEGER position{};
        position.QuadPart = persisted;
        if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
        {
            throw std::runtime_error("Cannot seek edit journal.");
        }
        try
        {
            for (size_t offset = 0; offset < bytes.size();)
            {
                DWORD written = 0,
                      count = static_cast<DWORD>((std::min)(bytes.size() - offset, size_t(16 * 1024 * 1024)));
#ifdef MULTIPAD4_APPEND_TEST
#include "../../tests/hooks/LazyDocument.cpp.03.inc"
#endif
                if (!WriteFile(file, bytes.data() + offset, count, &written, nullptr) || !written)
                {
                    throw std::runtime_error("Cannot write edit journal.");
                }
                offset += written;
            }
        }
        catch (...)
        {
            SetFilePointerEx(file, position, nullptr, FILE_BEGIN);
            SetEndOfFile(file);
            throw;
        }
        persisted += bytes.size();
    }
    void Flush()
    {
        if (used)
        {
            Persist(std::string_view(pending.data(), used));
            used = 0;
        }
    }

  public:
    Journal()
    {
        wchar_t directory[32768]{}, name[32768]{};
        if (!GetTempPathW(_countof(directory), directory) || !GetTempFileNameW(directory, L"MP4", 0, name))
        {
            throw std::runtime_error("Cannot create edit journal.");
        }
        file = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            DeleteFileW(name);
            throw std::runtime_error("Cannot open edit journal.");
        }
    }
    ~Journal()
    {
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
    }
    Position Append(std::string_view bytes)
    {
        std::lock_guard guard(mutex);
        const auto begin = size;
#ifdef MULTIPAD4_APPEND_BASELINE
#include "../../tests/hooks/LazyDocument.cpp.04.inc"
#else
        if (bytes.size() > pending.size() - used)
        {
            Flush();
        }
        if (bytes.size() >= pending.size())
        {
            Persist(bytes);
        }
        else
        {
            memcpy(pending.data() + used, bytes.data(), bytes.size());
            used += bytes.size();
        }
#endif
        size += bytes.size();
        return begin;
    }
    HANDLE ReadHandle()
    {
        const auto reader = ReOpenFile(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
        if (reader == INVALID_HANDLE_VALUE)
        {
            throw std::runtime_error("Cannot reopen edit journal.");
        }
        return reader;
    }
    void ReadInto(Position offset, size_t length, char* output, HANDLE reader = INVALID_HANDLE_VALUE)
    {
        std::unique_lock guard(mutex);
        if (offset > size || length > size - offset)
        {
            throw std::runtime_error("Invalid journal range.");
        }
        const auto diskLength =
            offset < persisted ? static_cast<size_t>((std::min)(Position(length), persisted - offset)) : 0;
        if (length > diskLength)
        {
            memcpy(output + diskLength, pending.data() + static_cast<size_t>(offset + diskLength - persisted),
                   length - diskLength);
        }
        if (reader != INVALID_HANDLE_VALUE)
        {
            guard.unlock();
        }
        else
        {
            reader = file;
        }
        if (diskLength)
        {
            LARGE_INTEGER position{};
            position.QuadPart = offset;
            if (!SetFilePointerEx(reader, position, nullptr, FILE_BEGIN))
            {
                throw std::runtime_error("Cannot seek edit journal.");
            }
        }
        for (size_t done = 0; done < diskLength;)
        {
            CheckCancel();
            DWORD got = 0, count = static_cast<DWORD>((std::min)(diskLength - done, size_t(16 * 1024 * 1024)));
            if (!ReadFile(reader, output + done, count, &got, nullptr) || !got)
            {
                throw std::runtime_error("Cannot read edit journal.");
            }
            done += got;
        }
    }
    std::string Read(Position offset, size_t length, HANDLE reader = INVALID_HANDLE_VALUE)
    {
        std::string bytes(length, '\0');
        ReadInto(offset, length, bytes.data(), reader);
        return bytes;
    }
};
struct JournalSession
{
    JournalHandle file = NoReader;
    ~JournalSession()
    {
        if (file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
    }
};
