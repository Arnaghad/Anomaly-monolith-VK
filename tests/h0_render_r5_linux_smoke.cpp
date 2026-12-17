#include "xrEngine/stdafx.h"
#include "xrEngine/Fmesh.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/RenderVisual.h"
#include "Layers/xrRenderPC_R4/r5_vulkan_render.h"
#include "Layers/xrRender/xrRender_console.h"
#include "xrEngine/IRender.h"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
bool test_model()
{
    const ogf_header header{
        xrOGF_FormatVersion, MT_NORMAL, 0,
        {{0.f, 0.f, 0.f}, {1.f, 1.f, 0.f}}, {{0.5f, 0.5f, 0.f}, 1.f}};
    struct MeshVertex
    {
        Fvector position;
        Fvector normal;
        Fvector2 uv;
    };
    const MeshVertex vertices[]{
        {{0.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 0.f}},
        {{1.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {1.f, 0.f}},
        {{0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 1.f}},
    };
    const u16 indices[]{0, 1, 2};

    CMemoryWriter mesh;
    mesh.open_chunk(OGF_HEADER);
    mesh.w(&header, sizeof(header));
    mesh.close_chunk();
    mesh.open_chunk(OGF_VERTICES);
    mesh.w_u32(0x112); // OGF vertex format for position, normal, and one UV set.
    mesh.w_u32(std::size(vertices));
    mesh.w(vertices, sizeof(vertices));
    mesh.close_chunk();
    mesh.open_chunk(OGF_INDICES);
    mesh.w_u32(std::size(indices));
    mesh.w(indices, sizeof(indices));
    mesh.close_chunk();

    IReader reader(mesh.pointer(), static_cast<int>(mesh.size()));
    auto* visual = Render->model_Create("l3_triangle", &reader);
    auto* duplicate = visual ? Render->model_Duplicate(visual) : nullptr;
    const bool loaded = visual && visual->getType() == MT_NORMAL &&
        visual->getVisData().sphere.R == 1.f && duplicate && duplicate != visual;
    Render->model_Delete(duplicate);
    Render->model_Delete(visual);
    return loaded;
}
}

int main()
{
    const auto work = std::filesystem::path(TEST_WORK_DIR) / "layer3";
    std::filesystem::create_directories(work / "appdata/logs");
    std::filesystem::create_directories(work / "gamedata/particles");
    const auto fsgame = work / "fsgame.ltx";
    std::ofstream config(fsgame);
    config << "$fs_root$ = false | false | " << work.string() << "/\n"
           << "$app_data_root$ = true | false | $fs_root$ | appdata\\\n"
           << "$level$ = false | false | $app_data_root$ | level\\\n"
           << "$logs$ = true | false | $app_data_root$ | logs\\\n"
           << "$game_data$ = true | false | $fs_root$ | gamedata\\\n"
           << "$game_particles$ = true | false | $game_data$ | particles\\\n";
    config.close();
    if (!config)
        return 1;

    Core._initialize("h0_render_r5_linux_smoke", nullptr, TRUE, fsgame.c_str());

    bool passed = false;
    {
        CConsole console;
        Console = &console;
        xrRender_R5_Connect();

        const bool registered = Render && RenderFactory && UIRender &&
            Render->get_generation() == IRender_interface::GENERATION_R2 &&
            console.Commands.contains("r5_aa_mode") && console.Commands.contains("r5_render_thread") &&
            console.Commands.contains("r__detail_radius");
        if (registered)
        {
            auto* thread_mode = console.Commands.at("r5_render_thread");
            const auto previous_mode = ps_r5_render_thread;
            thread_mode->Execute("0");
            const bool disabled = ps_r5_render_thread == 0;
            thread_mode->Execute("1");
            const bool enabled = ps_r5_render_thread == 1;
            ps_r5_render_thread = previous_mode;

            auto* shader = RenderFactory->CreateUIShader();
            if (shader)
            {
                RenderFactory->DestroyUIShader(shader);
                Render->create();
                passed = test_model() && disabled && enabled;
                Render->destroy();
            }
        }
        Console = nullptr;
    }
    Core._destroy();

    if (!passed)
    {
        std::cerr << "R5 registration, factory, or CPU visual lifecycle failed\n";
        return 1;
    }
    std::cout << "PASS h0_render_r5_linux_smoke\n";
}
