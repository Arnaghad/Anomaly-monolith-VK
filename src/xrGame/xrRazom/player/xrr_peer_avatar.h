#pragma once

#include "../../actor_mp_client.h"
#include "xrr_player_wire.h"

struct SHit;

// CActor-derived client entity for a peer player's third-person body.
// Never THE local player: net_Spawn strips M_SPAWN_OBJECT_ASPLAYER and
// [xrr_avatar] uses a no-op script_binding so db.actor is never clobbered.
class CXrrPeerAvatar : public CActorMP
{
    typedef CActorMP inherited;
    typedef CActor actor_inherited;

public:
    BOOL net_Spawn(CSE_Abstract* DC) override;
    void UpdateCL() override;

    bool accept_state_seq(u16 seq);
    void apply_player_state(const xrr::PlayerState& state);

    u32 xrr_wire_mstate() const { return m_xrr_wire_mstate; }
    u32 xrr_applied_count() const { return m_xrr_applied_count; }
    bool xrr_is_third_person() const { return cam_active != eacFirstEye; }

    // Owner-authoritative: ignore local damage on peer avatars.
    void Hit(SHit* pHDS) override {}

    // Bypass CActor::Die (death camera, game-over tutorial).
    void Die(CObject* who) override;

    // Server entity is a plain CSE_ALifeCreatureActor, not CSE_ActorMP.
    void net_Export(NET_Packet& packet) override { actor_inherited::net_Export(packet); }
    void net_Import(NET_Packet& packet) override { actor_inherited::net_Import(packet); }
    BOOL net_Relevant() override { return actor_inherited::net_Relevant(); }
    void OnEvent(NET_Packet& packet, u16 type) override { actor_inherited::OnEvent(packet, type); }

    // CActor's implementation uses a shared function-local static timer.
    void UpdateArtefactsOnBeltAndOutfit() override {}

    void TransferInfo(shared_str info_id, bool add_info) const override;
    bool HasInfo(shared_str info_id) const override;

protected:
    void cam_Set(EActorCameras style) override;

private:
    u32 m_xrr_wire_mstate{0};
    u32 m_xrr_applied_count{0};
    u16 m_xrr_state_seq{0};
    bool m_xrr_state_seq_known{false};
};
