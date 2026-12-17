#pragma once

#include "rhi/rhi_base.h"

namespace xray::render::rhi
{

enum class comparison_func : u8
{
    never = 1,
    less,
    equal,
    less_equal,
    greater,
    not_equal,
    greater_equal,
    always
};

} // namespace xray::render::rhi
