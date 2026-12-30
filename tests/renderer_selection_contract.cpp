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
            ExecutableRendererKind::R1, {"renderer_r1"},
            "-r5 -smap2048", "-r4", "renderer renderer_r5");
        CHECK(r1.token == "renderer_r1");
        CHECK(!r1.from_cli_override);
        CHECK(r1.ignored_messages.size() >= 3);

        const auto r3 = select_startup_renderer(
            ExecutableRendererKind::R3, {"renderer_r3"},
            "-r5", "-r2", "renderer renderer_r4");
        CHECK(r3.token == "renderer_r3");
        CHECK(!r3.from_cli_override);
        CHECK(r3.ignored_messages.size() >= 3);
    }

    // 3. R2 priority: process CLI > commandline.txt > user.ltx > default (r2.5 > r2 > r2a)
    {
        const std::vector<std::string> full_r2 = {"renderer_r2a", "renderer_r2", "renderer_r2.5"};

        // Process CLI wins over commandline.txt and user.ltx
        const auto p1 = select_startup_renderer(
            ExecutableRendererKind::R2, full_r2,
            "-r2 -smap2048", "-r2a", "renderer renderer_r2.5");
        CHECK(p1.token == "renderer_r2");
        CHECK(p1.from_cli_override);
        CHECK(p1.preserved_user_token == "renderer_r2.5");

        // commandline.txt wins over user.ltx when process CLI has no compatible flag (stale -r5 ignored)
        const auto p2 = select_startup_renderer(
            ExecutableRendererKind::R2, full_r2,
            "-r5 -smap2048", "-r2a", "renderer renderer_r2.5");
        CHECK(p2.token == "renderer_r2a");
        CHECK(p2.from_cli_override);
        CHECK(p2.preserved_user_token == "renderer_r2.5");
        CHECK(!p2.ignored_messages.empty());

        // user.ltx used when neither process CLI nor commandline.txt has R2 flag
        const auto p3 = select_startup_renderer(
            ExecutableRendererKind::R2, full_r2,
            "-smap2048", "-r5", "renderer renderer_r2");
        CHECK(p3.token == "renderer_r2");
        CHECK(!p3.from_cli_override);

        // Default fallback when no overrides and no R2 token in user.ltx
        const auto p4 = select_startup_renderer(
            ExecutableRendererKind::R2, full_r2,
            "", "", "renderer renderer_r5");
        CHECK(p4.token == "renderer_r2.5");

        // Limited GPU caps: PS 2.0 only -> only r2a and r2 supported -> fallback to r2, reject -r2.5
        const std::vector<std::string> limited_r2 = {"renderer_r2a", "renderer_r2"};
        const auto p5 = select_startup_renderer(
            ExecutableRendererKind::R2, limited_r2,
            "-r2.5", "", "");
        CHECK(p5.token == "renderer_r2");
        CHECK(!p5.from_cli_override);
        CHECK(!p5.ignored_messages.empty());
    }

    // 4. Standalone R4 (DX11) and NativeR5 (Vulkan) lock to their own renderer
    {
        const auto dx11 = select_startup_renderer(
            ExecutableRendererKind::R4, {"renderer_r4"},
            "-r5", "-r5", "renderer renderer_r5");
        CHECK(dx11.token == "renderer_r4");
        CHECK(!dx11.from_cli_override);
        CHECK(dx11.ignored_messages.size() >= 3);

        const auto vk = select_startup_renderer(
            ExecutableRendererKind::NativeR5, {"renderer_r5"},
            "-r4", "-r4", "renderer renderer_r4");
        CHECK(vk.token == "renderer_r5");
        CHECK(!vk.from_cli_override);
        CHECK(vk.ignored_messages.size() >= 3);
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

    // 7. -ltx parsing, executable basename mapping, and compiled token classification
    {
        CHECK(extract_ltx_config_name("") == "user.ltx");
        CHECK(extract_ltx_config_name("-smap2048 -ltxfoo bar.ltx") == "user.ltx");
        CHECK(extract_ltx_config_name("-ltx custom.ltx -r4") == "custom.ltx");
        CHECK(extract_ltx_config_name("-LTX \"my config.ltx\"") == "my config.ltx");

        CHECK(exe_basename_to_renderer_token("AnomalyDX11.exe") == "renderer_r4");
        CHECK(exe_basename_to_renderer_token("C:\\Game\\bin\\AnomalyDX11AVX.exe") == "renderer_r4");
        CHECK(exe_basename_to_renderer_token("/opt/bin/AnomalyVK") == "renderer_r5");
        CHECK(exe_basename_to_renderer_token("C:\\Game\\bin\\AnomalyVK.exe") == "renderer_r5");
        CHECK(exe_basename_to_renderer_token("xrEngine.exe").empty());

        CHECK(classify_compiled_tokens({"renderer_r1"}) == ExecutableRendererKind::R1);
        CHECK(classify_compiled_tokens({"renderer_r2a", "renderer_r2", "renderer_r2.5"}) == ExecutableRendererKind::R2);
        CHECK(classify_compiled_tokens({"renderer_r3"}) == ExecutableRendererKind::R3);
        CHECK(classify_compiled_tokens({"renderer_r4"}) == ExecutableRendererKind::R4);
        CHECK(classify_compiled_tokens({"renderer_r5"}) == ExecutableRendererKind::NativeR5);
        CHECK(classify_compiled_tokens({"renderer_r4", "renderer_r5"}) == ExecutableRendererKind::CombinedR4R5);
    }

    // 8. CombinedR4R5 priority: process CLI > exe basename > commandline.txt > user.ltx > R4 default
    {
        const std::vector<std::string> both = {"renderer_r4", "renderer_r5"};

        // Process CLI -r4 beats AnomalyVK.exe, commandline.txt -r5, and user.ltx renderer_r5
        const auto c1 = select_startup_renderer(
            ExecutableRendererKind::CombinedR4R5, both,
            "-r4 -smap2048", "-r5", "renderer renderer_r5", "C:\\Game\\bin\\AnomalyVK.exe");
        CHECK(c1.token == "renderer_r4");
        CHECK(c1.from_cli_override);
        CHECK(c1.preserved_user_token == "renderer_r5");
        CHECK(c1.selection_source == "process CLI");

        // AnomalyDX11AVX.exe beats commandline.txt -r5 and user.ltx renderer_r5
        const auto c2 = select_startup_renderer(
            ExecutableRendererKind::CombinedR4R5, both,
            "-smap2048", "-r5", "renderer renderer_r5", "C:\\Game\\bin\\AnomalyDX11AVX.exe");
        CHECK(c2.token == "renderer_r4");
        CHECK(c2.from_cli_override);
        CHECK(c2.preserved_user_token == "renderer_r5");
        CHECK(c2.selection_source == "executable name");

        // AnomalyVK.exe beats commandline.txt -r4 and user.ltx renderer_r4
        const auto c3 = select_startup_renderer(
            ExecutableRendererKind::CombinedR4R5, both,
            "", "-r4", "renderer renderer_r4", "AnomalyVK.exe");
        CHECK(c3.token == "renderer_r5");
        CHECK(c3.from_cli_override);
        CHECK(c3.preserved_user_token == "renderer_r4");
        CHECK(c3.selection_source == "executable name");

        // Neutral xrEngine.exe: commandline.txt > user.ltx > R4 default
        const auto c4 = select_startup_renderer(
            ExecutableRendererKind::CombinedR4R5, both,
            "", "-r5", "renderer renderer_r4", "xrEngine.exe");
        CHECK(c4.token == "renderer_r5");
        CHECK(c4.from_cli_override);
        CHECK(c4.selection_source == "commandline.txt");

        const auto c5 = select_startup_renderer(
            ExecutableRendererKind::CombinedR4R5, both,
            "", "", "renderer renderer_r5", "xrEngine.exe");
        CHECK(c5.token == "renderer_r5");
        CHECK(!c5.from_cli_override);
        CHECK(c5.selection_source == "user.ltx");

        const auto c6 = select_startup_renderer(
            ExecutableRendererKind::CombinedR4R5, both,
            "", "", "", "xrEngine.exe");
        CHECK(c6.token == "renderer_r4");
        CHECK(!c6.from_cli_override);
        CHECK(c6.selection_source == "default");
    }

    // 9. Mock probe isolation & single fallback for CombinedR4R5
    {
        const std::vector<std::string> both = {"renderer_r4", "renderer_r5"};

        // Explicit -r4 with stale -r5 in BOTH config files -> ZERO R5 probe calls!
        int r4_calls = 0;
        int r5_calls = 0;
        auto probe_ok = [&](std::string_view tok, std::string&) -> bool
        {
            if (tok == "renderer_r4") ++r4_calls;
            if (tok == "renderer_r5") ++r5_calls;
            return true;
        };
        const auto p1 = resolve_startup_renderer_with_probes(
            ExecutableRendererKind::CombinedR4R5, both,
            "-r4", "-r5", "renderer renderer_r5", "xrEngine.exe", probe_ok);
        CHECK(p1.token == "renderer_r4");
        CHECK(r4_calls == 1 && r5_calls == 0);
        CHECK(!p1.fallback_used);

        // AnomalyDX11AVX.exe with stale -r5 in BOTH config files -> ZERO R5 probe calls!
        r4_calls = r5_calls = 0;
        const auto p2 = resolve_startup_renderer_with_probes(
            ExecutableRendererKind::CombinedR4R5, both,
            "", "-r5", "renderer renderer_r5", "AnomalyDX11AVX.exe", probe_ok);
        CHECK(p2.token == "renderer_r4");
        CHECK(r4_calls == 1 && r5_calls == 0);

        // R5 requested but R5 probe fails -> single fallback to R4, preserving user_saved_token
        r4_calls = r5_calls = 0;
        auto probe_r5_fail = [&](std::string_view tok, std::string& reason) -> bool
        {
            if (tok == "renderer_r5") { ++r5_calls; reason = "vulkan-1.dll missing"; return false; }
            if (tok == "renderer_r4") { ++r4_calls; return true; }
            return false;
        };
        const auto p3 = resolve_startup_renderer_with_probes(
            ExecutableRendererKind::CombinedR4R5, both,
            "", "", "renderer renderer_r5", "xrEngine.exe", probe_r5_fail);
        CHECK(p3.token == "renderer_r4");
        CHECK(p3.fallback_used && p3.from_cli_override && p3.preserved_user_token == "renderer_r5");
        CHECK(r5_calls == 1 && r4_calls == 1);
        CHECK(p3.probe_failures.size() == 1);

        // R4 requested and R4 probe fails -> ZERO R5 probe calls, clean DX11 error
        r4_calls = r5_calls = 0;
        auto probe_r4_fail = [&](std::string_view tok, std::string& reason) -> bool
        {
            if (tok == "renderer_r4") { ++r4_calls; reason = "DX11 unavailable"; return false; }
            if (tok == "renderer_r5") { ++r5_calls; return true; }
            return false;
        };
        const auto p4 = resolve_startup_renderer_with_probes(
            ExecutableRendererKind::CombinedR4R5, both,
            "-r4", "", "", "xrEngine.exe", probe_r4_fail);
        CHECK(p4.token.empty());
        CHECK(r4_calls == 1 && r5_calls == 0);
        CHECK(p4.probe_failures.size() == 1);

        // R5 requested and BOTH fail -> both failures recorded
        r4_calls = r5_calls = 0;
        auto probe_both_fail = [&](std::string_view tok, std::string& reason) -> bool
        {
            if (tok == "renderer_r5") { ++r5_calls; reason = "Vulkan 1.4 missing"; return false; }
            if (tok == "renderer_r4") { ++r4_calls; reason = "DX11 missing"; return false; }
            return false;
        };
        const auto p5 = resolve_startup_renderer_with_probes(
            ExecutableRendererKind::CombinedR4R5, both,
            "-r5", "", "", "xrEngine.exe", probe_both_fail);
        CHECK(p5.token.empty());
        CHECK(r5_calls == 1 && r4_calls == 1);
        CHECK(p5.probe_failures.size() == 2);
    }

    std::cout << "[PASS] renderer_selection_contract\n";
    return 0;
}
