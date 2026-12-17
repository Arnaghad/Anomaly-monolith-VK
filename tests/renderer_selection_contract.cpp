#include "renderer_selection.h"

#include <iostream>
#include <string>
#include <vector>

using namespace xray::render_select;

#define CHECK(cond)                                                                           \
    do                                                                                        \
    {                                                                                         \
        if (!(cond))                                                                          \
        {                                                                                     \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n";      \
            return 1;                                                                         \
        }                                                                                     \
    } while (0)

int main()
{
    // 1. Whole-token CLI parsing (-r2 must NOT match -r2a or -r2.5)
    {
        CHECK(has_cli_flag("-r2a -smap2048", "-r2a"));
        CHECK(!has_cli_flag("-r2a -smap2048", "-r2"));
        CHECK(!has_cli_flag("-r2.5 -smap2048", "-r2"));
        CHECK(has_cli_flag("-smap2048 -r2", "-r2"));
        CHECK(has_cli_flag("-r2.5", "-r2.5"));
    }

    // 2. R1 and R3 lock to their own renderer and ignore stale -r5 / foreign user.ltx
    {
        const auto r1 = select_startup_renderer(
            ExecutableRendererKind::R1, false, {"renderer_r1"},
            "-r5 -smap2048", "-r4", "anomalydx8.exe", "renderer renderer_r5");
        CHECK(r1.token == "renderer_r1");
        CHECK(!r1.from_cli_override);
        CHECK(r1.ignored_messages.size() >= 3);

        const auto r3 = select_startup_renderer(
            ExecutableRendererKind::R3, false, {"renderer_r3"},
            "-r5", "-r2", "anomalydx10.exe", "renderer renderer_r4");
        CHECK(r3.token == "renderer_r3");
        CHECK(!r3.from_cli_override);
        CHECK(r3.ignored_messages.size() >= 3);
    }

    // 3. R2 priority: process CLI > commandline.txt > user.ltx > default (r2.5 > r2 > r2a)
    {
        const std::vector<std::string> full_r2 = {"renderer_r2a", "renderer_r2", "renderer_r2.5"};

        // Process CLI wins over commandline.txt and user.ltx
        const auto p1 = select_startup_renderer(
            ExecutableRendererKind::R2, false, full_r2,
            "-r2 -smap2048", "-r2a", "anomalydx9.exe", "renderer renderer_r2.5");
        CHECK(p1.token == "renderer_r2");
        CHECK(p1.from_cli_override);
        CHECK(p1.preserved_user_token == "renderer_r2.5");

        // commandline.txt wins over user.ltx when process CLI has no compatible flag (stale -r5 ignored)
        const auto p2 = select_startup_renderer(
            ExecutableRendererKind::R2, false, full_r2,
            "-r5 -smap2048", "-r2a", "anomalydx9.exe", "renderer renderer_r2.5");
        CHECK(p2.token == "renderer_r2a");
        CHECK(p2.from_cli_override);
        CHECK(p2.preserved_user_token == "renderer_r2.5");
        CHECK(!p2.ignored_messages.empty());

        // user.ltx used when neither process CLI nor commandline.txt has R2 flag
        const auto p3 = select_startup_renderer(
            ExecutableRendererKind::R2, false, full_r2,
            "-smap2048", "-r5", "anomalydx9.exe", "renderer renderer_r2");
        CHECK(p3.token == "renderer_r2");
        CHECK(!p3.from_cli_override);

        // Default fallback when no overrides and no R2 token in user.ltx
        const auto p4 = select_startup_renderer(
            ExecutableRendererKind::R2, false, full_r2,
            "", "", "anomalydx9.exe", "renderer renderer_r5");
        CHECK(p4.token == "renderer_r2.5");

        // Limited GPU caps: PS 2.0 only -> only r2a and r2 supported -> fallback to r2, reject -r2.5
        const std::vector<std::string> limited_r2 = {"renderer_r2a", "renderer_r2"};
        const auto p5 = select_startup_renderer(
            ExecutableRendererKind::R2, false, limited_r2,
            "-r2.5", "", "anomalydx9.exe", "");
        CHECK(p5.token == "renderer_r2");
        CHECK(!p5.from_cli_override);
        CHECK(!p5.ignored_messages.empty());
    }

    // 4. R4 + R5 bridge selection
    {
        const std::vector<std::string> r4_r5 = {"renderer_r4", "renderer_r5"};
        const auto vk = select_startup_renderer(
            ExecutableRendererKind::R4, true, r4_r5,
            "", "", "AnomalyVK.exe", "renderer renderer_r4");
        CHECK(vk.token == "renderer_r5");

        const auto dx11 = select_startup_renderer(
            ExecutableRendererKind::R4, true, r4_r5,
            "-r5", "", "AnomalyDX11.exe", "renderer renderer_r4");
        CHECK(dx11.token == "renderer_r5");
        CHECK(dx11.from_cli_override);
        CHECK(dx11.preserved_user_token == "renderer_r4");
    }

    // 5. Runtime lock & one-shot CLI override preservation across execUserScript()
    {
        RuntimeRendererState st;
        st.cli_override = true;
        st.user_saved_token = "renderer_r2.5";
        CHECK(st.on_execute("renderer_r2a"));
        CHECK(st.should_apply_active_flags());

        st.startup_locked = true;
        st.executing_user_script = true;
        CHECK(!st.on_execute("renderer_r2"));
        CHECK(!st.should_apply_active_flags());
        CHECK(st.user_saved_token == "renderer_r2");
        CHECK(st.token_to_save("renderer_r2a") == "renderer_r2");

        // Interactive menu change clears CLI override and saves new choice
        st.executing_user_script = false;
        CHECK(st.on_execute("renderer_r2.5"));
        CHECK(!st.cli_override);
        CHECK(st.token_to_save("renderer_r2.5") == "renderer_r2.5");
    }

    // 6. P3 flag table
    {
        const auto f1 = compute_renderer_flags("renderer_r1");
        CHECK(!f1.rs_r2 && !f1.rs_r3 && !f1.rs_r4 && f1.r2_sun_static && !f1.r2_advanced_pp && f1.g_current_renderer == 1);

        const auto f2a = compute_renderer_flags("renderer_r2a");
        CHECK(f2a.rs_r2 && !f2a.rs_r3 && !f2a.rs_r4 && f2a.r2_sun_static && !f2a.r2_advanced_pp && f2a.g_current_renderer == 2);

        const auto f2 = compute_renderer_flags("renderer_r2");
        CHECK(f2.rs_r2 && !f2.rs_r3 && !f2.rs_r4 && !f2.r2_sun_static && !f2.r2_advanced_pp && f2.g_current_renderer == 2);

        const auto f25 = compute_renderer_flags("renderer_r2.5");
        CHECK(f25.rs_r2 && !f25.rs_r3 && !f25.rs_r4 && !f25.r2_sun_static && f25.r2_advanced_pp && f25.g_current_renderer == 2);

        const auto f3 = compute_renderer_flags("renderer_r3");
        CHECK(!f3.rs_r2 && f3.rs_r3 && !f3.rs_r4 && !f3.r2_sun_static && f3.r2_advanced_pp && f3.g_current_renderer == 3);

        const auto f4 = compute_renderer_flags("renderer_r4");
        CHECK(!f4.rs_r2 && !f4.rs_r3 && f4.rs_r4 && !f4.r2_sun_static && f4.r2_advanced_pp && f4.g_current_renderer == 0);

        const auto f5 = compute_renderer_flags("renderer_r5");
        CHECK(!f5.rs_r2 && !f5.rs_r3 && f5.rs_r4 && !f5.r2_sun_static && f5.r2_advanced_pp && f5.g_current_renderer == 0);
    }

    std::cout << "[PASS] renderer_selection_contract\n";
    return 0;
}
