#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace xray::physics::bullet {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

// Exact bit layout matching X-Ray SGameMtl::Flags (src/xrEngine/GameMtlLib.h)
enum GameMtlFlags : uint32_t {
    flBreakable         = (1u << 0u),
    flBounceable        = (1u << 2u),
    flSkidmark          = (1u << 3u),
    flBloodmark         = (1u << 4u),
    flClimable          = (1u << 5u),
    flPassable          = (1u << 7u),
    flDynamic           = (1u << 8u),
    flLiquid            = (1u << 9u),
    flSuppressShadows   = (1u << 10u),
    flSuppressWallmarks = (1u << 11u),
    flActorObstacle     = (1u << 12u),
    flNoRicoshet        = (1u << 13u),
    flInjurious         = (1u << 28u),
    flShootable         = (1u << 29u),
    flTransparent       = (1u << 30u),
    flSlowDown          = (1u << 31u),
};

// Portable representation of X-Ray SGameMtl physics & ballistic attributes
struct GameMaterial {
    int32_t id = -1;
    uint16_t index = 0;
    std::string name = "default";
    std::string desc;
    uint32_t flags = 0;

    // Physics parameters
    float ph_friction = 1.0f;
    float ph_damping = 1.0f;
    float ph_spring = 1.0f;
    float ph_bounce_start_velocity = 0.0f;
    float ph_bouncing = 0.1f;

    // Ballistics / flotation / gameplay factors
    float flotation_factor = 1.0f;
    float shoot_factor = 0.0f;
    float shoot_factor_mp = 0.0f;
    float bounce_damage_factor = 1.0f;
    float injurious_speed = 0.0f;
    float vis_transparency_factor = 0.0f;
    float snd_occlusion_factor = 0.0f;
    float density_factor = 0.0f;

    bool has_flag(uint32_t mask) const noexcept { return (flags & mask) != 0u; }
};

// Resolved material-pair contact parameters mirroring Physics.cpp::CollideIntoGroup
struct ResolvedContactSurface {
    bool do_collide = true;
    bool apply_slowdown = false;
    bool is_liquid = false;
    bool is_climable = false;
    bool bounce_enabled = false;

    float friction = 1.0f;
    float restitution = 0.0f;
    float bounce_vel_threshold = 0.0f;
    float spring = 0.0f;
    float damping = 0.0f;
    float erp = 0.2f;
    float cfm = 1e-5f;
    float slowdown_factor = 1.0f;
};

struct ContactEvent {
    uint16_t material_idx_a = 0;
    uint16_t material_idx_b = 0;
    int32_t body_id_a = -1;
    int32_t body_id_b = -1;
    Vec3 point{};
    Vec3 normal_on_b{};
    float penetration_depth = 0.0f;
    float approach_speed = 0.0f;
};

using ContactCallback = std::function<void(const ContactEvent& ev, ResolvedContactSurface& surface)>;

// X-Ray CBulletManager::ObjectHit ballistic evaluation input/output
struct BallisticRayState {
    Vec3 position{};
    Vec3 direction{}; // unit vector
    float speed = 0.0f;
    float max_speed = 0.0f;
    float armor_piercing = 0.0f;
    float base_power = 1.0f;
    float base_impulse = 1.0f;
    float collision_energy_min = 0.80f;
    float collision_energy_max = 0.99f;
    bool allow_ricochet = true;
    bool ricochet_was = false;
};

enum class BallisticOutcome : uint8_t {
    PassThrough = 0,
    Penetrate   = 1,
    Ricochet    = 2,
    Stopped     = 3,
};

struct BallisticImpactResult {
    BallisticOutcome outcome = BallisticOutcome::Stopped;
    float new_speed = 0.0f;
    Vec3 new_direction{};
    float hit_power = 0.0f;
    float hit_impulse = 0.0f;
    float energy_lost = 0.0f;
};

class GameMaterialMatrix {
public:
    // X-Ray world spring / damping constants from Physics.cpp (base_fixed_step=0.02, fixed_step=0.01)
    static constexpr float kBaseFixedStep = 0.02f;
    static constexpr float kBaseErp = 0.54545456f;
    static constexpr float kBaseCfm = 1.1363636e-6f;
    static constexpr float kDefaultFixedStep = 0.01f;

    GameMaterialMatrix();

    void clear();
    uint16_t add_material(GameMaterial mtl);
    const GameMaterial& get_by_index(uint16_t idx) const;
    const GameMaterial* find_by_name(const std::string& name) const;
    size_t count() const noexcept { return m_materials.size(); }

    // Binary gamemtl.xr serialization & deserialization (exact X-Ray chunk IDs 0x1000..0x1008)
    bool load_from_gamemtl_bytes(const uint8_t* data, size_t size);
    std::vector<uint8_t> save_to_gamemtl_bytes() const;

    // Resolve X-Ray ODE/Bullet contact parameters for a pair of material indices
    ResolvedContactSurface resolve_contact(
        uint16_t mat_idx_a,
        uint16_t mat_idx_b,
        float fixed_step = kDefaultFixedStep,
        float approach_speed = 0.0f) const;

    // Evaluate X-Ray CBulletManager::ObjectHit penetration / ricochet / stop
    // ricochet_roll in [0.2, 0.6] is injected deterministically for parity testing.
    BallisticImpactResult evaluate_ballistic_impact(
        BallisticRayState& bullet,
        const Vec3& hit_normal,
        uint16_t target_material_idx,
        float thickness_meters = 0.0f,
        float ricochet_roll = 0.4f) const;

    static float compute_world_spring() noexcept;
    static float compute_world_damping() noexcept;
    static float compute_erp(float spring, float damping, float step) noexcept;
    static float compute_cfm(float spring, float damping, float step) noexcept;

private:
    std::vector<GameMaterial> m_materials;
    std::unordered_map<std::string, uint16_t> m_name_to_idx;
    GameMaterial m_fallback;
};

} // namespace xray::physics::bullet
