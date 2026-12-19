#include "xrEngine/stdafx.h"
#include "xrEngine/Fmesh.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/RenderVisual.h"
#include "Layers/xrRender_R5/r5_vulkan_render.h"
#include "Layers/xrRender_R5/r5_level_materials.h"
#include "Layers/xrRender_VK/scene/vk_level_loader.h"
#include "Layers/xrRender/xrRender_console.h"
#include "Layers/xrRender/blenders/BlenderDesc.h"
#include "Layers/xrRender/blenders/Blender_CLSID.h"
#include "xrEngine/IRender.h"
#include "xrEngine/Properties.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
bool test_level_materials()
{
    CMemoryWriter fs;
    fs.open_chunk(2);
    auto write_entry = [&](u32 chunk, CLASS_ID cls, LPCSTR name, u16 version)
    {
        fs.open_chunk(chunk);
        CBlender_DESC desc;
        desc.CLS = cls;
        xr_strcpy(desc.cName, name);
        desc.version = version;
        fs.w(&desc, sizeof(desc));
        xrP_Integer priority;
        xrP_BOOL strict_sorting;
        string64 empty{};
        xrPWRITE_MARKER(fs, "General");
        xrPWRITE_PROP(fs, "Priority", xrPID_INTEGER, priority);
        xrPWRITE_PROP(fs, "Strict sorting", xrPID_BOOL, strict_sorting);
        xrPWRITE_MARKER(fs, "Base texture");
        xrPWRITE_PROP(fs, "Name", xrPID_TEXTURE, empty);
        xrPWRITE_PROP(fs, "Transform", xrPID_MATRIX, empty);
        if (cls == B_BmmD)
        {
            string64 detail = "primary_detail";
            xrPWRITE_MARKER(fs, "Detail map");
            xrPWRITE_PROP(fs, "Name", xrPID_TEXTURE, detail);
            xrPWRITE_PROP(fs, "Transform", xrPID_MATRIX, empty);
            if (version >= 3)
            {
                string64 layers[] = {"red", "green", "blue", "alpha"};
                for (auto& layer : layers)
                    xrPWRITE_PROP(fs, "Layer", xrPID_TEXTURE, layer);
            }
        }
        else if (version > 0)
        {
            xrP_TOKEN tessellation;
            tessellation.IDselected = 3;
            tessellation.Count = 1;
            xrPWRITE_PROP(fs, "Tessellation", xrPID_TOKEN, tessellation);
            xrP_TOKEN::Item value{3, "TESS_PN+HM"};
            fs.w(&value, sizeof(value));
        }
        fs.close_chunk();
    };
    write_entry(0, B_BmmD, "legacy_terrain", 2);
    write_entry(1, B_BmmD, "rgba_terrain", 3);
    write_entry(2, B_DEFAULT, "legacy_flat", 0);
    write_entry(3, B_DEFAULT, "tessellated_flat", 1);
    fs.close_chunk();

    xray::render::vulkan::level_data level;
    for (auto* name : {"legacy_terrain", "rgba_terrain", "legacy_flat", "tessellated_flat"})
        level.shaders.emplace_back().shader = name;
    IReader library(fs.pointer(), static_cast<int>(fs.size()));
    xray::render::vulkan::read_terrain_materials(library, level);

    const std::array<std::string, 5> legacy_details{
        "detail\\detail_grnd_grass", "detail\\detail_grnd_asphalt",
        "detail\\detail_grnd_earth", "detail\\detail_grnd_yantar", "primary_detail"};
    const std::array<std::string, 5> rgba_details{"red", "green", "blue", "alpha", "primary_detail"};
    return level.shaders[0].terrain_details == legacy_details && level.shaders[1].terrain_details == rgba_details &&
        level.shaders[2].tessellation_method == 0 && level.shaders[3].tessellation_method == 3;
}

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

    const auto fsgame_path = fsgame.string();
    Core._initialize("h0_render_r5_smoke", nullptr, TRUE, fsgame_path.c_str());

    bool passed = false;
    {
        CConsole console;
        Console = &console;
        // The engine can construct a FactoryPtr before renderer registration.
        auto* const early_factory = []
        {
            FactoryPtr<IUIShader> early_shader;
            return early_shader ? RenderFactory : nullptr;
        }();
        xrRender_R5_Connect();

        const bool registered = early_factory && early_factory == RenderFactory && Render && UIRender &&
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
                passed = test_model() && test_level_materials() && disabled && enabled;
                Render->destroy();
            }
        }
        Console = nullptr;
    }
    Core._destroy();

    if (!passed)
    {
        std::cerr << "R5 registration, factory, CPU visual lifecycle, or material decoding failed\n";
        return 1;
    }
    std::cout << "PASS R5 renderer smoke test\n";
}
