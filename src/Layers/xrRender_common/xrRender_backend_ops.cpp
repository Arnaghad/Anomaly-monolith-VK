#include "xrRender_common_pch.h"
#include "xrRender_backend_ops.h"

namespace xray::render::common
{
namespace
{
const VisualBackendOps s_null_ops{};
const VisualBackendOps* s_active_ops = &s_null_ops;
} // namespace

void SetVisualBackendOps(const VisualBackendOps* ops) noexcept
{
    s_active_ops = ops ? ops : &s_null_ops;
}

const VisualBackendOps& GetVisualBackendOps() noexcept
{
    return *s_active_ops;
}
} // namespace xray::render::common
