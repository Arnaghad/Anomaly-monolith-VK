#pragma once

#include "../../actor_mp_client.h"
#include "xrr_player_wire.h"
#include "xrr_phased_gesture.h"

#include <optional>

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
    void apply_equipped(const xrr::PlayerEquipped& equipped);
    void apply_weapon_state(const xrr::WeaponStateEdge& edge);
    bool reconcile_equipped_weapon();
    void apply_death();
    void apply_peer_anim(const xrr::PeerAnim& anim);
    void set_xrr_player_id(u64 id) { m_xrr_player_id = id; }
    u64 xrr_player_id() const { return m_xrr_player_id; }
    MotionID xrr_head_motion() override;
    MotionID xrr_full_body_motion() override;

    void OnItemTake(CInventoryItem* inventory_item) override;

    u32 xrr_wire_mstate() const { return m_xrr_wire_mstate; }
    u32 xrr_applied_count() const { return m_xrr_applied_count; }
    u32 xrr_equipped_count() const { return m_xrr_equipped_count; }
    bool xrr_is_third_person() const { return cam_active != eacFirstEye; }
    float xrr_radiation() const { return m_xrr_radiation; }
    pcstr xrr_active_weapon_section() const;
    u16 xrr_active_slot() const;

    // Owner-authoritative: forward hits to the owning peer instead of applying local damage.
    void Hit(SHit* pHDS) override;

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
    void reconcile_weapon_state();

    u32 m_xrr_wire_mstate{0};
    u32 m_xrr_applied_count{0};
    u32 m_xrr_equipped_count{0};
    float m_xrr_radiation{0.f};
    u16 m_xrr_state_seq{0};
    bool m_xrr_state_seq_known{false};
    bool m_xrr_equipped_known{false};
    xr_string m_xrr_want_weapon;
    u8 m_xrr_want_slot{0};
    u8 m_xrr_want_addons{0};
    u8 m_xrr_want_fire_mode{xrr::xrr_wpn_mode_unstated};
    u8 m_xrr_want_gl_mode{0};
    u16 m_xrr_want_weapon_id{xrr::xrr_no_item_id};
    std::optional<xrr::WeaponStateEdge> m_xrr_pending_weapon_state;
    u64 m_xrr_player_id{0};
    IRenderVisual* m_xrr_head_visual{nullptr};
    MotionID m_xrr_head_talk;
    MotionID m_xrr_head_idle;
    bool m_xrr_was_talking{false};
    xrr::XrrPhasedGesture m_xrr_phased_gesture;
    ref_sound m_xrr_emote_sound;
};
