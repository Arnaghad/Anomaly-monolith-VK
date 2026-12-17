#include "sync.h"
#include "platform.h"

#include <cstring>
#include <new>

#if XRAY_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace xray::pal
{

#if XRAY_PLATFORM_WINDOWS

static_assert(sizeof(CRITICAL_SECTION) <= 64, "CRITICAL_SECTION exceeds opaque recursive_mutex storage");
static_assert(sizeof(SRWLOCK) <= 64, "SRWLOCK exceeds opaque rw_lock storage");

static inline CRITICAL_SECTION* as_cs(unsigned char* storage) noexcept
{
    return reinterpret_cast<CRITICAL_SECTION*>(storage);
}

static inline SRWLOCK* as_srw(unsigned char* storage) noexcept
{
    return reinterpret_cast<SRWLOCK*>(storage);
}

recursive_mutex::recursive_mutex()
{
    InitializeCriticalSection(as_cs(storage_));
}

recursive_mutex::~recursive_mutex()
{
    DeleteCriticalSection(as_cs(storage_));
}

void recursive_mutex::lock()
{
    EnterCriticalSection(as_cs(storage_));
}

void recursive_mutex::unlock()
{
    LeaveCriticalSection(as_cs(storage_));
}

bool recursive_mutex::try_lock()
{
    return TryEnterCriticalSection(as_cs(storage_)) != FALSE;
}

rw_lock::rw_lock()
{
    InitializeSRWLock(as_srw(storage_));
}

rw_lock::~rw_lock() = default;

void rw_lock::lock_exclusive()
{
    AcquireSRWLockExclusive(as_srw(storage_));
}

void rw_lock::unlock_exclusive()
{
    ReleaseSRWLockExclusive(as_srw(storage_));
}

bool rw_lock::try_lock_exclusive()
{
    return TryAcquireSRWLockExclusive(as_srw(storage_)) != FALSE;
}

void rw_lock::lock_shared()
{
    AcquireSRWLockShared(as_srw(storage_));
}

void rw_lock::unlock_shared()
{
    ReleaseSRWLockShared(as_srw(storage_));
}

bool rw_lock::try_lock_shared()
{
    return TryAcquireSRWLockShared(as_srw(storage_)) != FALSE;
}

std::uint64_t current_thread_id() noexcept
{
    return static_cast<std::uint64_t>(GetCurrentThreadId());
}

void set_current_thread_name(const char* name) noexcept
{
    if (!name || !name[0])
        return;

    using SetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    const HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    if (!kernel32)
        return;

    const auto fn = reinterpret_cast<SetThreadDescriptionFn>(GetProcAddress(kernel32, "SetThreadDescription"));
    if (!fn)
        return;

    wchar_t wide_name[128]{};
    const int converted = MultiByteToWideChar(CP_UTF8, 0, name, -1, wide_name, static_cast<int>(sizeof(wide_name) / sizeof(wide_name[0])));
    if (converted > 0)
        fn(GetCurrentThread(), wide_name);
}

#else // POSIX

static_assert(sizeof(pthread_mutex_t) <= 64, "pthread_mutex_t exceeds opaque recursive_mutex storage");
static_assert(sizeof(pthread_rwlock_t) <= 64, "pthread_rwlock_t exceeds opaque rw_lock storage");

static inline pthread_mutex_t* as_pmtx(unsigned char* storage) noexcept
{
    return reinterpret_cast<pthread_mutex_t*>(storage);
}

static inline pthread_rwlock_t* as_prwl(unsigned char* storage) noexcept
{
    return reinterpret_cast<pthread_rwlock_t*>(storage);
}

recursive_mutex::recursive_mutex()
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(as_pmtx(storage_), &attr);
    pthread_mutexattr_destroy(&attr);
}

recursive_mutex::~recursive_mutex()
{
    pthread_mutex_destroy(as_pmtx(storage_));
}

void recursive_mutex::lock()
{
    pthread_mutex_lock(as_pmtx(storage_));
}

void recursive_mutex::unlock()
{
    pthread_mutex_unlock(as_pmtx(storage_));
}

bool recursive_mutex::try_lock()
{
    return pthread_mutex_trylock(as_pmtx(storage_)) == 0;
}

rw_lock::rw_lock()
{
    pthread_rwlock_init(as_prwl(storage_), nullptr);
}

rw_lock::~rw_lock()
{
    pthread_rwlock_destroy(as_prwl(storage_));
}

void rw_lock::lock_exclusive()
{
    pthread_rwlock_wrlock(as_prwl(storage_));
}

void rw_lock::unlock_exclusive()
{
    pthread_rwlock_unlock(as_prwl(storage_));
}

bool rw_lock::try_lock_exclusive()
{
    return pthread_rwlock_trywrlock(as_prwl(storage_)) == 0;
}

void rw_lock::lock_shared()
{
    pthread_rwlock_rdlock(as_prwl(storage_));
}

void rw_lock::unlock_shared()
{
    pthread_rwlock_unlock(as_prwl(storage_));
}

bool rw_lock::try_lock_shared()
{
    return pthread_rwlock_tryrdlock(as_prwl(storage_)) == 0;
}

std::uint64_t current_thread_id() noexcept
{
#if XRAY_PLATFORM_LINUX
    return static_cast<std::uint64_t>(::syscall(SYS_gettid));
#else
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pthread_self()));
#endif
}

void set_current_thread_name(const char* name) noexcept
{
    if (!name || !name[0])
        return;

#if XRAY_PLATFORM_LINUX
    char truncated[16]{};
    std::strncpy(truncated, name, 15);
    truncated[15] = '\0';
    pthread_setname_np(pthread_self(), truncated);
#endif
}

#endif // XRAY_PLATFORM_WINDOWS

} // namespace xray::pal
