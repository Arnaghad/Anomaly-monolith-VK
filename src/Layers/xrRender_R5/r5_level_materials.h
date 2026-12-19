#pragma once

class IReader;

namespace xray::render::vulkan
{
struct level_data;

void read_terrain_materials(IReader& library, level_data& level);
}
