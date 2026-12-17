#include "file_mapping.h"
#include "platform.h"

#include <utility>

#if XRAY_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace xray::pal
{

std::size_t allocation_granularity() noexcept
{
#if XRAY_PLATFORM_WINDOWS
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return si.dwAllocationGranularity ? static_cast<std::size_t>(si.dwAllocationGranularity) : 65536u;
#else
    const long page = ::sysconf(_SC_PAGESIZE);
    return page > 0 ? static_cast<std::size_t>(page) : 4096u;
#endif
}

mapped_view::~mapped_view()
{
    unmap();
}

mapped_view::mapped_view(mapped_view&& other) noexcept
    : base_ptr(std::exchange(other.base_ptr, nullptr))
    , data_ptr(std::exchange(other.data_ptr, nullptr))
    , mapped_size(std::exchange(other.mapped_size, 0))
    , view_size(std::exchange(other.view_size, 0))
{
}

mapped_view& mapped_view::operator=(mapped_view&& other) noexcept
{
    if (this != &other)
    {
        unmap();
        base_ptr = std::exchange(other.base_ptr, nullptr);
        data_ptr = std::exchange(other.data_ptr, nullptr);
        mapped_size = std::exchange(other.mapped_size, 0);
        view_size = std::exchange(other.view_size, 0);
    }
    return *this;
}

void mapped_view::unmap() noexcept
{
    if (base_ptr)
    {
#if XRAY_PLATFORM_WINDOWS
        UnmapViewOfFile(base_ptr);
        (void)mapped_size;
#else
        if (mapped_size > 0)
            ::munmap(base_ptr, mapped_size);
#endif
    }
    base_ptr = nullptr;
    data_ptr = nullptr;
    mapped_size = 0;
    view_size = 0;
}

mapped_file::~mapped_file()
{
    close();
}

mapped_file::mapped_file(mapped_file&& other) noexcept
    : file_handle_(std::exchange(other.file_handle_, nullptr))
    , mapping_handle_(std::exchange(other.mapping_handle_, nullptr))
    , fd_(std::exchange(other.fd_, -1))
    , size_(std::exchange(other.size_, 0))
    , open_(std::exchange(other.open_, false))
{
}

mapped_file& mapped_file::operator=(mapped_file&& other) noexcept
{
    if (this != &other)
    {
        close();
        file_handle_ = std::exchange(other.file_handle_, nullptr);
        mapping_handle_ = std::exchange(other.mapping_handle_, nullptr);
        fd_ = std::exchange(other.fd_, -1);
        size_ = std::exchange(other.size_, 0);
        open_ = std::exchange(other.open_, false);
    }
    return *this;
}

bool mapped_file::open_readonly(const char* path) noexcept
{
    close();
    if (!path || !path[0])
        return false;

#if XRAY_PLATFORM_WINDOWS
    HANDLE hf = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart <= 0)
    {
        CloseHandle(hf);
        return false;
    }

    HANDLE hm = CreateFileMappingA(hf, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hm)
    {
        CloseHandle(hf);
        return false;
    }

    file_handle_ = hf;
    mapping_handle_ = hm;
    size_ = static_cast<std::uint64_t>(fsz.QuadPart);
    open_ = true;
    return true;
#else
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
        return false;

    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0)
    {
        ::close(fd);
        return false;
    }

    fd_ = fd;
    size_ = static_cast<std::uint64_t>(st.st_size);
    open_ = true;
    return true;
#endif
}

void mapped_file::close() noexcept
{
#if XRAY_PLATFORM_WINDOWS
    if (mapping_handle_)
        CloseHandle(static_cast<HANDLE>(mapping_handle_));
    if (file_handle_)
        CloseHandle(static_cast<HANDLE>(file_handle_));
#else
    if (fd_ >= 0)
        ::close(fd_);
#endif
    file_handle_ = nullptr;
    mapping_handle_ = nullptr;
    fd_ = -1;
    size_ = 0;
    open_ = false;
}

mapped_view mapped_file::map_view(std::uint64_t offset, std::size_t length) const noexcept
{
    mapped_view view;
    if (!open_ || length == 0 || offset >= size_)
        return view;

    std::size_t clamped_len = length;
    if (offset + clamped_len > size_)
        clamped_len = static_cast<std::size_t>(size_ - offset);

    const std::size_t gran = allocation_granularity();
    const std::uint64_t aligned_offset = (offset / gran) * gran;
    const std::size_t delta = static_cast<std::size_t>(offset - aligned_offset);
    const std::size_t map_len = delta + clamped_len;

#if XRAY_PLATFORM_WINDOWS
    const DWORD off_hi = static_cast<DWORD>(aligned_offset >> 32);
    const DWORD off_lo = static_cast<DWORD>(aligned_offset & 0xFFFFFFFFULL);
    void* base = MapViewOfFile(static_cast<HANDLE>(mapping_handle_), FILE_MAP_READ, off_hi, off_lo, map_len);
    if (!base)
        return view;
#else
    void* base = ::mmap(nullptr, map_len, PROT_READ, MAP_PRIVATE, fd_, static_cast<off_t>(aligned_offset));
    if (base == MAP_FAILED)
        return view;
#endif

    view.base_ptr = base;
    view.data_ptr = static_cast<const std::uint8_t*>(base) + delta;
    view.mapped_size = map_len;
    view.view_size = clamped_len;
    return view;
}

} // namespace xray::pal
