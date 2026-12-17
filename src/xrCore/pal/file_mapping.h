#pragma once

#include <cstddef>
#include <cstdint>

namespace xray::pal
{

std::size_t allocation_granularity() noexcept;

struct mapped_view
{
    void* base_ptr = nullptr;
    const std::uint8_t* data_ptr = nullptr;
    std::size_t mapped_size = 0;
    std::size_t view_size = 0;

    mapped_view() = default;
    ~mapped_view();

    mapped_view(const mapped_view&) = delete;
    mapped_view& operator=(const mapped_view&) = delete;
    mapped_view(mapped_view&& other) noexcept;
    mapped_view& operator=(mapped_view&& other) noexcept;

    const std::uint8_t* data() const noexcept { return data_ptr; }
    std::size_t size() const noexcept { return view_size; }
    bool valid() const noexcept { return data_ptr != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    void unmap() noexcept;
};

class mapped_file
{
public:
    mapped_file() = default;
    ~mapped_file();

    mapped_file(const mapped_file&) = delete;
    mapped_file& operator=(const mapped_file&) = delete;
    mapped_file(mapped_file&& other) noexcept;
    mapped_file& operator=(mapped_file&& other) noexcept;

    bool open_readonly(const char* path) noexcept;
    void close() noexcept;

    bool is_open() const noexcept { return open_; }
    std::uint64_t file_size() const noexcept { return size_; }

    mapped_view map_view(std::uint64_t offset, std::size_t length) const noexcept;
    void* native_mapping_handle() const noexcept { return mapping_handle_; }

private:
    void* file_handle_ = nullptr;
    void* mapping_handle_ = nullptr;
    int fd_ = -1;
    std::uint64_t size_ = 0;
    bool open_ = false;
};

} // namespace xray::pal
