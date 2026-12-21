#pragma once

#include "../../xrServer.h"
#include "../core/xrr_id_space.h"

namespace xrr
{
class ServerIdAllocator final : public IdAllocator
{
public:
    explicit ServerIdAllocator(xrServer& server) : server_(server) {}

    std::uint32_t free_count() const override { return server_.free_id_count(); }
    bool is_free(std::uint16_t id) const override { return server_.xrr_id_is_free(id); }
    std::uint16_t allocate() override { return server_.PerformIDgen(no_entity_id); }
    bool reserve(std::uint16_t id) override
    {
        if (!server_.xrr_id_is_free(id))
            return false;
        server_.PerformIDgen(id);
        return true;
    }
    void release(std::uint16_t id) override { server_.FreeID(id, 0); }

private:
    xrServer& server_;
};
}
