#include "pal/case_insensitive_path.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

#define TEST_CHECK(cond)                                                              \
    do                                                                                \
    {                                                                                 \
        if (!(cond))                                                                  \
        {                                                                             \
            std::fprintf(stderr, "TEST_CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::abort();                                                             \
        }                                                                             \
    } while (0)

int main()
{
    namespace fs = std::filesystem;

    xray::pal::clear_case_insensitive_path_cache();

    const fs::path base = fs::temp_directory_path() / "monolith_h1_ci_vfs_test";
    std::error_code ec;
    fs::remove_all(base, ec);

    const fs::path nested_dir = base / "GameData" / "Configs" / "Text" / "UKR";
    TEST_CHECK(fs::create_directories(nested_dir, ec));

    const fs::path actual_file = nested_dir / "Ui_Main_Test.XML";
    {
        std::ofstream f(actual_file, std::ios::binary | std::ios::trunc);
        TEST_CHECK(f.is_open());
        f << "<string_table></string_table>\n";
    }

    // 1. Wrong case relative segments with forward slashes
    fs::path resolved;
    TEST_CHECK(xray::pal::resolve_path_case_insensitive_segments(base, "gamedata/configs/text/ukr/ui_main_test.xml", resolved));
    TEST_CHECK(fs::equivalent(resolved, actual_file));

    // 2. Backslash segments (typical X-Ray .ltx / .script notation)
    resolved.clear();
    TEST_CHECK(xray::pal::resolve_path_case_insensitive_segments(base, R"(GAMEDATA\configs\TEXT\uKr\UI_MAIN_TEST.xml)", resolved));
    TEST_CHECK(fs::equivalent(resolved, actual_file));

    // 3. Full path lookup with wrong case on case-sensitive POSIX FS
    resolved.clear();
    const fs::path wrong_case_full = base / "gamedata" / "CONFIGS" / "text" / "ukr" / "ui_main_test.xml";
    TEST_CHECK(xray::pal::resolve_path_case_insensitive(wrong_case_full, resolved));
    TEST_CHECK(fs::equivalent(resolved, actual_file));

    // 4. Repeat lookup hits cache
    resolved.clear();
    TEST_CHECK(xray::pal::resolve_path_case_insensitive(wrong_case_full, resolved));
    TEST_CHECK(fs::equivalent(resolved, actual_file));

    // 5. Reject '..' traversal in relative resolver
    TEST_CHECK(!xray::pal::resolve_path_case_insensitive_segments(nested_dir, "../UKR/Ui_Main_Test.XML", resolved));

    // 6. Non-existent file returns false
    TEST_CHECK(!xray::pal::resolve_path_case_insensitive(base / "gamedata" / "missing_file.ltx", resolved));

    xray::pal::clear_case_insensitive_path_cache();
    fs::remove_all(base, ec);

    std::puts("[PASS] h1_vfs_case_insensitive_contract");
    return 0;
}
