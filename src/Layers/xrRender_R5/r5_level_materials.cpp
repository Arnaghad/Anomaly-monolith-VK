#include "stdafx.h"
#include "r5_level_materials.h"

#include "../../xrEngine/Properties.h"
#include "../xrRender/blenders/BlenderDesc.h"
#include "../xrRender/blenders/Blender_CLSID.h"
#include "../xrRender_VK/scene/vk_level_loader.h"

#include <algorithm>

namespace xray::render::vulkan
{
namespace
{
// Blender entries in shaders.xr begin with the common material properties.
void skip_blender_properties(IReader& entry)
{
    xrP_Integer priority;
    xrP_BOOL strict_sorting;
    string64 field;
    entry.advance(sizeof(CBlender_DESC));
    xrPREAD_MARKER(entry);
    xrPREAD_PROP(entry, xrPID_INTEGER, priority);
    xrPREAD_PROP(entry, xrPID_BOOL, strict_sorting);
    xrPREAD_MARKER(entry);
    xrPREAD_PROP(entry, xrPID_TEXTURE, field);
    xrPREAD_PROP(entry, xrPID_MATRIX, field);
}
} // namespace

void read_terrain_materials(IReader& library, level_data& level)
{
    if (IReader* blenders = library.open_chunk(2))
    {
        u32 id = 0;
        IReader* entry = nullptr;
        while ((entry = blenders->open_chunk_iterator(id, entry)) != nullptr)
        {
            if (entry->length() < sizeof(CBlender_DESC))
                continue;
            CBlender_DESC desc;
            entry->r(&desc, sizeof(desc));
            if (desc.CLS != B_BmmD && desc.CLS != B_DEFAULT)
                continue;
            auto const matches = [&desc](level_shader_entry const& shader)
            {
                return _stricmp(shader.shader.c_str(), desc.cName) == 0;
            };
            if (std::none_of(level.shaders.begin(), level.shaders.end(), matches))
                continue;

            if (desc.CLS == B_BmmD)
            {
                entry->rewind();
                skip_blender_properties(*entry);
                string64 detail, transform;
                string64 layers[4] = {"detail\\detail_grnd_grass", "detail\\detail_grnd_asphalt",
                    "detail\\detail_grnd_earth", "detail\\detail_grnd_yantar"};
                auto& reader = *entry;
                xrPREAD_MARKER(reader);
                xrPREAD_PROP(reader, xrPID_TEXTURE, detail);
                xrPREAD_PROP(reader, xrPID_MATRIX, transform);
                if (desc.version >= 3)
                    for (auto& layer : layers)
                        xrPREAD_PROP(reader, xrPID_TEXTURE, layer);
                for (auto& shader : level.shaders)
                    if (matches(shader))
                        shader.terrain_details = {layers[0], layers[1], layers[2], layers[3], detail};
            }
            else if (desc.CLS == B_DEFAULT && desc.version > 0)
            {
                entry->rewind();
                skip_blender_properties(*entry);
                xrP_TOKEN value;
                auto& reader = *entry;
                xrPREAD_PROP(reader, xrPID_TOKEN, value);
                u8 const tess = static_cast<u8>(value.IDselected);
                for (auto& shader : level.shaders)
                    if (matches(shader))
                        shader.tessellation_method = tess;
            }
        }
        blenders->close();
    }
}
} // namespace xray::render::vulkan
