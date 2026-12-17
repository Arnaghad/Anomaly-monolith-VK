#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace xray::pal
{

struct clipboard_handler
{
    void (*copy_text)(const char* text) = nullptr;
    bool (*paste_text)(char* buffer, std::uint32_t buffer_size) = nullptr;
};

void set_clipboard_handler(clipboard_handler handler) noexcept;
void clipboard_copy(const char* text) noexcept;
bool clipboard_paste(char* buffer, std::uint32_t buffer_size) noexcept;

std::uint64_t current_process_id() noexcept;
std::string get_env(const char* name);
bool get_environment_variable(const char* name, std::string& out_value);

std::filesystem::path executable_path();
std::filesystem::path executable_directory();

class dynamic_library
{
public:
    dynamic_library() noexcept = default;
    ~dynamic_library() noexcept;

    dynamic_library(const dynamic_library&) = delete;
    dynamic_library& operator=(const dynamic_library&) = delete;

    dynamic_library(dynamic_library&& other) noexcept;
    dynamic_library& operator=(dynamic_library&& other) noexcept;

    bool open(const std::filesystem::path& path, bool search_library_dir = false);
    void close() noexcept;

    bool valid() const noexcept { return m_handle != nullptr; }
    explicit operator bool() const noexcept { return valid(); }
    void* raw_handle() const noexcept { return m_handle; }

    void* symbol(const char* name) const noexcept;

    template <typename Fn>
    Fn symbol_as(const char* name) const noexcept
    {
        return reinterpret_cast<Fn>(symbol(name));
    }

    const std::string& last_error() const noexcept { return m_last_error; }

private:
    void* m_handle = nullptr;
    std::string m_last_error;
};

struct process_result
{
    int exit_code = -1;
    bool started = false;
    std::string output;
    std::string launch_error;
};

process_result run_process(
    const std::filesystem::path& executable,
    const std::vector<std::string>& args
);

// Detects hybrid P-core + E-core topology (Windows/Proton) and returns the logical
// processor bitmask for performance cores (0 if topology is uniform or unavailable).
std::uint64_t performance_core_affinity_mask() noexcept;

// Pins the calling thread to performance cores (and elevates priority slightly) when
// a hybrid CPU topology is detected. Returns the applied affinity mask (0 if unchanged).
std::uint64_t pin_current_thread_to_performance_cores(bool elevate_priority = true) noexcept;

} // namespace xray::pal
