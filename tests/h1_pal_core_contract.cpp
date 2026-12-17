#include "pal/platform.h"
#include "pal/platform_surface.h"
#include "pal/clock.h"
#include "pal/sync.h"
#include "pal/file_mapping.h"
#include "pal/diagnostics.h"
#include "pal/os.h"

#include "_types.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#define TEST_CHECK(cond)                                                              \
    do                                                                                \
    {                                                                                 \
        if (!(cond))                                                                  \
        {                                                                             \
            std::fprintf(stderr, "TEST_CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::abort();                                                             \
        }                                                                             \
    } while (0)

namespace
{

void test_types_and_surface_handle()
{
    TEST_CHECK(sizeof(void*) == 8);
    TEST_CHECK(sizeof(s8) == 1 && sizeof(u8) == 1);
    TEST_CHECK(sizeof(s16) == 2 && sizeof(u16) == 2);
    TEST_CHECK(sizeof(s32) == 4 && sizeof(u32) == 4);
    TEST_CHECK(sizeof(s64) == 8 && sizeof(u64) == 8);
    TEST_CHECK(sizeof(f32) == 4 && sizeof(f64) == 8);

    xray::pal::native_surface_handle empty;
    TEST_CHECK(!empty.valid());
    TEST_CHECK(!static_cast<bool>(empty));

    const auto wayland = xray::pal::native_surface_handle::from_wayland(0x1111ULL, 0x2222ULL);
    TEST_CHECK(wayland.valid());
    TEST_CHECK(wayland.kind == xray::pal::native_surface_kind::wayland);
    TEST_CHECK(wayland.display == 0x1111ULL);
    TEST_CHECK(wayland.handle == 0x2222ULL);

    const auto x11 = xray::pal::native_surface_handle::from_x11_xlib(0x3333ULL, 0x4444ULL);
    TEST_CHECK(x11.valid());
    TEST_CHECK(wayland != x11);

    std::unordered_set<xray::pal::native_surface_handle> set;
    set.insert(wayland);
    set.insert(x11);
    TEST_CHECK(set.size() == 2);
}

void test_clock()
{
    TEST_CHECK(xray::pal::monotonic_frequency_hz() == 1'000'000'000ULL);
    const std::uint64_t t0 = xray::pal::monotonic_now_ns();
    xray::pal::sleep_ms(12);
    const std::uint64_t t1 = xray::pal::monotonic_now_ns();
    TEST_CHECK(t1 > t0);
    TEST_CHECK((t1 - t0) >= 5'000'000ULL);
}

void test_sync()
{
    xray::pal::recursive_mutex mtx;
    mtx.lock();
    mtx.lock();
    TEST_CHECK(mtx.try_lock());
    mtx.unlock();
    mtx.unlock();
    mtx.unlock();

    int shared_counter = 0;
    constexpr int kThreads = 4;
    constexpr int kIters = 2000;
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t)
    {
        workers.emplace_back([&mtx, &shared_counter]()
        {
            xray::pal::set_current_thread_name("h1_sync_worker");
            for (int i = 0; i < kIters; ++i)
            {
                mtx.lock();
                mtx.lock();
                ++shared_counter;
                mtx.unlock();
                mtx.unlock();
            }
        });
    }
    for (auto& w : workers)
        w.join();
    TEST_CHECK(shared_counter == kThreads * kIters);

    xray::pal::rw_lock rw;
    rw.lock_shared();
    TEST_CHECK(rw.try_lock_shared());
    rw.unlock_shared();
    rw.unlock_shared();

    rw.lock_exclusive();
    TEST_CHECK(!rw.try_lock_shared());
    rw.unlock_exclusive();
    TEST_CHECK(xray::pal::current_thread_id() != 0);
}

void test_file_mapping()
{
    const auto tmp_dir = std::filesystem::temp_directory_path();
    const auto sample_path = tmp_dir / "monolith_h1_mmap_sample.bin";

    const std::size_t gran = xray::pal::allocation_granularity();
    TEST_CHECK(gran >= 4096);

    const std::size_t total_size = gran + 1024;
    std::vector<std::uint8_t> payload(total_size);
    for (std::size_t i = 0; i < total_size; ++i)
        payload[i] = static_cast<std::uint8_t>((i * 131U + 17U) & 0xFFU);

    {
        std::ofstream out(sample_path, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    xray::pal::mapped_file mf;
    TEST_CHECK(mf.open_readonly(sample_path.string().c_str()));
    TEST_CHECK(mf.is_open());
    TEST_CHECK(mf.file_size() == total_size);

    // Map crossing allocation granularity at an unaligned offset.
    const std::uint64_t off = gran - 128;
    const std::size_t len = 512;
    auto view = mf.map_view(off, len);
    TEST_CHECK(view.valid());
    TEST_CHECK(view.size() == len);
    TEST_CHECK(std::memcmp(view.data(), payload.data() + off, len) == 0);
    view.unmap();
    TEST_CHECK(!view.valid());

    mf.close();
    TEST_CHECK(!mf.is_open());

    std::error_code ec;
    std::filesystem::remove(sample_path, ec);
}

void test_diagnostics_and_os()
{
    TEST_CHECK(xray::pal::current_process_id() != 0);
    (void)xray::pal::is_debugger_present();

    const std::string trace = xray::pal::capture_stack_trace(0, 16);
    TEST_CHECK(!trace.empty());

    const auto crash_path = std::filesystem::temp_directory_path() / "monolith_h1_crash_test.txt";
    TEST_CHECK(xray::pal::write_crash_report(crash_path.string().c_str(), "H1 contract probe"));

    std::ifstream in(crash_path);
    TEST_CHECK(in.is_open());
    std::string first_line;
    std::getline(in, first_line);
    TEST_CHECK(first_line == "MONOLITH_CRASH_REPORT v1");
    in.close();

    std::error_code ec;
    std::filesystem::remove(crash_path, ec);
}

} // namespace

int main()
{
    test_types_and_surface_handle();
    test_clock();
    test_sync();
    test_file_mapping();
    test_diagnostics_and_os();
    std::puts("[PASS] h1_pal_core_contract");
    return 0;
}
