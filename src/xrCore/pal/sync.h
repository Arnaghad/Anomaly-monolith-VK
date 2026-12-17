#pragma once

#include <cstddef>
#include <cstdint>

namespace xray::pal
{

class recursive_mutex
{
public:
    recursive_mutex();
    ~recursive_mutex();

    recursive_mutex(const recursive_mutex&) = delete;
    recursive_mutex& operator=(const recursive_mutex&) = delete;
    recursive_mutex(recursive_mutex&&) = delete;
    recursive_mutex& operator=(recursive_mutex&&) = delete;

    void lock();
    void unlock();
    bool try_lock();

private:
    alignas(8) unsigned char storage_[64]{};
};

class rw_lock
{
public:
    rw_lock();
    ~rw_lock();

    rw_lock(const rw_lock&) = delete;
    rw_lock& operator=(const rw_lock&) = delete;
    rw_lock(rw_lock&&) = delete;
    rw_lock& operator=(rw_lock&&) = delete;

    void lock_exclusive();
    void unlock_exclusive();
    bool try_lock_exclusive();

    void lock_shared();
    void unlock_shared();
    bool try_lock_shared();

private:
    alignas(8) unsigned char storage_[64]{};
};

std::uint64_t current_thread_id() noexcept;
void set_current_thread_name(const char* name) noexcept;

} // namespace xray::pal
