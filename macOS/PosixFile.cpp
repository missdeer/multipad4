#include "LazyDocument.h"
#include "PosixJournal.h"
#include "highway/Storage.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace files
{
struct MappedFile::Impl
{
    int fd = -1;
    struct stat version{};
    uint64_t read = 0;
    ~Impl()
    {
        if (fd >= 0)
        {
            close(fd);
        }
    }
    void check() const
    {
        struct stat current{};
        if (fstat(fd, &current) || current.st_size != version.st_size ||
            current.st_mtimespec.tv_sec != version.st_mtimespec.tv_sec ||
            current.st_mtimespec.tv_nsec != version.st_mtimespec.tv_nsec)
        {
            throw std::runtime_error("source changed");
        }
    }
};

MappedFile::MappedFile(const std::filesystem::path& path, ReadStats*, bool, bool, ReadBackend)
    : impl(std::make_unique<Impl>())
{
    impl->fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (impl->fd < 0 || fstat(impl->fd, &impl->version) || !S_ISREG(impl->version.st_mode))
    {
        throw std::runtime_error("open");
    }
}
MappedFile::MappedFile(const MappedFile& source, int) : impl(std::make_unique<Impl>())
{
    impl->fd = fcntl(source.impl->fd, F_DUPFD_CLOEXEC, 0);
    if (impl->fd < 0)
    {
        throw std::runtime_error("dup");
    }
    impl->version = source.impl->version;
}
MappedFile::~MappedFile() = default;
std::unique_ptr<MappedFile> MappedFile::NewReadSession() const
{
    return std::unique_ptr<MappedFile>(new MappedFile(*this, 0));
}
unsigned long long MappedFile::Size() const
{
    return impl->version.st_size;
}
unsigned long long MappedFile::BytesRead() const
{
    return impl->read;
}
std::string MappedFile::Read(unsigned long long offset, size_t count)
{
    impl->check();
    std::string result(count, '\0');
    large::ReadAt(impl->fd, offset, count, result.data());
    impl->check();
    impl->read += count;
    return result;
}
void MappedFile::Visit(unsigned long long offset, size_t count, const ChunkConsumer& consume)
{
    consume(Read(offset, count));
}

void WriteAtomicChunks(const std::filesystem::path& path, const std::function<void(const ChunkConsumer&)>& produce,
                       const std::function<void()>& validate, const std::function<void()>& committed)
{
    auto temp = (path.parent_path() / ".multipad4.XXXXXX").string();
    int fd = mkstemp(temp.data());
    if (fd < 0)
    {
        throw std::runtime_error("mkstemp");
    }
    try
    {
        struct stat before{};
        const bool exists = stat(path.c_str(), &before) == 0;
        produce(
            [fd](std::string_view part)
            {
                while (!part.empty())
                {
                    const auto n = write(fd, part.data(), part.size());
                    if (n < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    if (n <= 0)
                    {
                        throw std::runtime_error("write");
                    }
                    part.remove_prefix(n);
                }
            });
        if (exists && fchmod(fd, before.st_mode & 0777))
        {
            throw std::runtime_error("chmod");
        }
        if (fsync(fd))
        {
            throw std::runtime_error("fsync");
        }
        const int status = close(fd);
        fd = -1;
        if (status)
        {
            throw std::runtime_error("close");
        }
        if (validate)
        {
            validate();
        }
        struct stat after{};
        if (exists != (stat(path.c_str(), &after) == 0) || before.st_ino != after.st_ino ||
            before.st_size != after.st_size || before.st_mtimespec.tv_sec != after.st_mtimespec.tv_sec ||
            before.st_mtimespec.tv_nsec != after.st_mtimespec.tv_nsec)
        {
            throw std::runtime_error("destination changed");
        }
        if (rename(temp.c_str(), path.c_str()))
        {
            throw std::runtime_error("rename");
        }
    }
    catch (...)
    {
        if (fd >= 0)
        {
            close(fd);
        }
        unlink(temp.c_str());
        throw;
    }
    if (committed)
    {
        committed();
    }
}
} // namespace files

void simd::IndexLines(std::string_view bytes, unsigned width, bool little, std::vector<uint32_t>& ends)
{
    const auto unit = [&](size_t i)
    {
        const auto first = static_cast<unsigned char>(bytes[i]);
        if (width == 1)
        {
            return int(first);
        }
        const auto next = static_cast<unsigned char>(bytes[i + 1]);
        return little ? first | next << 8 : next | first << 8;
    };
    for (size_t i = 0; i < bytes.size(); i += width)
    {
        const int c = unit(i);
        if (c == '\r' && i + width < bytes.size() && unit(i + width) == '\n')
        {
            continue;
        }
        if (c == '\r' || c == '\n')
        {
            ends.push_back(i + width);
        }
    }
}
