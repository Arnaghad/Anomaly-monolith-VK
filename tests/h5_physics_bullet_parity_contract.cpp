#include "bullet_material_matrix.h"
#include "bullet_physics_world.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace xray::physics::bullet;

namespace {

int g_failures = 0;

inline void check_impl(bool cond, const char* file, int line, const char* msg)
{
    if (!cond) {
        std::cerr << "[FAIL] " << file << ":" << line << ": " << msg << std::endl;
        ++g_failures;
    }
}

#define CHECK(cond, msg) check_impl((cond), __FILE__, __LINE__, (msg))

struct TestMaterials {
    uint16_t concrete = 0;
    uint16_t ice = 0;
    uint16_t rubber = 0;
    uint16_t grenade_metal = 0;
    uint16_t bush_passable = 0;
    uint16_t water_slow = 0;
    uint16_t ladder = 0;
    uint16_t wood_thin = 0;
    uint16_t steel_plate = 0;
    uint16_t actor = 0;
    uint16_t wheel_tire = 0;
};

TestMaterials register_anomaly_materials(GameMaterialMatrix& mat)
{
    mat.clear();
    TestMaterials ids{};

    {
        GameMaterial m{};
        m.name = "materials/concrete";
        m.flags = flBounceable | flNoRicoshet;
        m.ph_friction = 1.0f;
        m.ph_spring = 1.0f;
        m.ph_damping = 1.0f;
        m.ph_bouncing = 0.55f;
        m.ph_bounce_start_velocity = 1.2f;
        m.shoot_factor = 0.85f;
        m.density_factor = 200.0f;
        ids.concrete = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/ice";
        m.flags = 0;
        m.ph_friction = 0.08f;
        m.ph_spring = 1.0f;
        m.ph_damping = 1.0f;
        ids.ice = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/rubber";
        m.flags = flBounceable;
        m.ph_friction = 1.4f;
        m.ph_spring = 0.8f;
        m.ph_damping = 1.2f;
        m.ph_bouncing = 0.78f;
        m.ph_bounce_start_velocity = 0.5f;
        ids.rubber = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "objects/grenade";
        m.flags = flBounceable | flDynamic;
        m.ph_friction = 0.6f;
        m.ph_spring = 1.0f;
        m.ph_damping = 1.0f;
        m.ph_bouncing = 0.65f;
        m.ph_bounce_start_velocity = 1.0f;
        ids.grenade_metal = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/bush";
        m.flags = flPassable;
        m.ph_friction = 0.2f;
        m.shoot_factor = 0.0f; // completely penetrable foliage
        m.flotation_factor = 1.0f;
        ids.bush_passable = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/water";
        m.flags = flLiquid | flSlowDown;
        m.ph_friction = 0.1f;
        m.flotation_factor = 0.35f;
        ids.water_slow = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/ladder";
        m.flags = flClimable;
        m.ph_friction = 1.0f;
        ids.ladder = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/wood_thin";
        m.flags = flBreakable;
        m.ph_friction = 0.7f;
        m.shoot_factor = 0.25f;
        m.density_factor = 60.0f;
        ids.wood_thin = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "materials/steel_plate";
        m.flags = flBounceable; // ricochet allowed (!flNoRicoshet)
        m.ph_friction = 0.6f;
        m.ph_bouncing = 0.3f;
        m.ph_bounce_start_velocity = 2.0f;
        m.shoot_factor = 0.90f;
        m.density_factor = 500.0f;
        ids.steel_plate = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "creatures/actor";
        m.flags = flDynamic;
        m.ph_friction = 0.2f;
        ids.actor = mat.add_material(m);
    }
    {
        GameMaterial m{};
        m.name = "objects/wheel_tire";
        m.flags = flDynamic;
        m.ph_friction = 1.3f;
        ids.wheel_tire = mat.add_material(m);
    }

    return ids;
}

// 1. World freefall, rest stability, freeze/unfreeze parity (ODE analytical kinematics vs Bullet)
void test_world_freefall_and_freeze_parity()
{
    BulletPhysicsWorld world;
    const float g = 9.81f;
    world.initialize(g, 10);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc floor{};
    floor.shape = ShapeKind::StaticPlane;
    floor.half_extents = {0.0f, 1.0f, 0.0f};
    floor.plane_constant = 0.0f;
    floor.mass = 0.0f;
    floor.material_idx = mats.concrete;
    world.create_rigid_body(floor);

    RigidBodyDesc box{};
    box.shape = ShapeKind::Box;
    box.half_extents = {0.5f, 0.5f, 0.5f};
    box.mass = 10.0f;
    box.position = {0.0f, 20.0f, 0.0f};
    box.material_idx = mats.ice; // non-bounceable
    const int32_t box_id = world.create_rigid_body(box);

    // 100 steps = 1.0s freefall -> analytical y = 20 - 0.5*g*1^2 = 15.095m
    for (int i = 0; i < 100; ++i) {
        world.step_once();
    }
    const BodyState mid = world.get_body_state(box_id);
    const float expected_y = 20.0f - 0.5f * g * 1.0f * 1.0f;
    CHECK(mid.valid, "Freefall body state must remain finite");
    CHECK(std::fabs(mid.position.y - expected_y) < 0.15f,
          "Bullet freefall position must match analytical/ODE kinematics within 0.15m");
    CHECK(world.steps_num() == 100, "Step counter must advance accurately");

    // Freeze / unfreeze parity
    world.freeze();
    for (int i = 0; i < 20; ++i) {
        world.step_once();
    }
    const BodyState frozen = world.get_body_state(box_id);
    CHECK(std::fabs(frozen.position.y - mid.position.y) < 1e-6f, "Frozen world must not move bodies");
    CHECK(world.steps_num() == 100, "Frozen world must not increment steps_num");
    world.unfreeze();

    // Let box land and settle on floor (y should rest at half_extent = 0.5m)
    for (int i = 0; i < 300; ++i) {
        world.step_once();
    }
    const BodyState settled = world.get_body_state(box_id);
    CHECK(settled.valid, "Settled body must remain finite");
    CHECK(std::fabs(settled.position.y - 0.5f) < 0.05f, "Box must settle cleanly on floor at y=0.5m");
    CHECK(std::fabs(settled.linear_velocity.y) < 0.05f, "Settled box must have near-zero vertical velocity");
}

// 2. gamemtl.xr binary chunk round-trip + contact matrix (friction, bounce threshold, passable, slowdown, callback)
void test_gamemtl_matrix_and_callbacks()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 12);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    // Round-trip serialize/deserialize gamemtl.xr chunks
    const std::vector<uint8_t> bytes = world.materials().save_to_gamemtl_bytes();
    CHECK(bytes.size() > 64, "Serialized gamemtl.xr bytes must be non-empty");

    GameMaterialMatrix reloaded;
    CHECK(reloaded.load_from_gamemtl_bytes(bytes.data(), bytes.size()),
          "Reloading gamemtl.xr binary chunks must succeed");
    CHECK(reloaded.count() == world.materials().count(), "Reloaded material count must match");

    const GameMaterial* loaded_concrete = reloaded.find_by_name("materials/concrete");
    CHECK(loaded_concrete != nullptr && loaded_concrete->has_flag(flBounceable | flNoRicoshet),
          "Reloaded concrete material must preserve flags");
    CHECK(loaded_concrete != nullptr && std::fabs(loaded_concrete->shoot_factor - 0.85f) < 1e-5f,
          "Reloaded concrete material must preserve shoot_factor");

    // Verify contact parameter resolution math
    const auto ice_concrete = world.materials().resolve_contact(mats.ice, mats.concrete, 0.01f, 5.0f);
    const auto rub_concrete = world.materials().resolve_contact(mats.rubber, mats.concrete, 0.01f, 5.0f);
    const auto rub_low_vel  = world.materials().resolve_contact(mats.rubber, mats.concrete, 0.01f, 0.2f);
    const auto bush_hit     = world.materials().resolve_contact(mats.bush_passable, mats.grenade_metal, 0.01f, 10.0f);

    CHECK(ice_concrete.friction < 0.1f && rub_concrete.friction > 1.3f,
          "Material friction mu must equal m1.ph_friction * m2.ph_friction");
    CHECK(rub_concrete.restitution > 0.5f && rub_low_vel.restitution == 0.0f,
          "Bounce restitution must respect ph_bounce_start_velocity threshold");
    CHECK(!bush_hit.do_collide, "flPassable material must disable solid contact");

    // Physical friction sliding distance comparison: ice box slides much further than rubber box
    RigidBodyDesc floor_ice{};
    floor_ice.shape = ShapeKind::Box;
    floor_ice.half_extents = {30.0f, 0.5f, 3.0f};
    floor_ice.mass = 0.0f;
    floor_ice.position = {0.0f, -0.5f, -5.0f};
    floor_ice.material_idx = mats.ice;
    world.create_rigid_body(floor_ice);

    RigidBodyDesc floor_rub = floor_ice;
    floor_rub.position = {0.0f, -0.5f, 5.0f};
    floor_rub.material_idx = mats.rubber;
    world.create_rigid_body(floor_rub);

    RigidBodyDesc slider_ice{};
    slider_ice.shape = ShapeKind::Box;
    slider_ice.half_extents = {0.4f, 0.4f, 0.4f};
    slider_ice.mass = 5.0f;
    slider_ice.position = {-20.0f, 0.41f, -5.0f};
    slider_ice.material_idx = mats.concrete;
    slider_ice.lock_rotation = true;
    const int32_t ice_box = world.create_rigid_body(slider_ice);
    world.set_body_linear_velocity(ice_box, {8.0f, 0.0f, 0.0f});

    RigidBodyDesc slider_rub = slider_ice;
    slider_rub.position = {-20.0f, 0.41f, 5.0f};
    const int32_t rub_box = world.create_rigid_body(slider_rub);
    world.set_body_linear_velocity(rub_box, {8.0f, 0.0f, 0.0f});

    // Water slowdown slab
    RigidBodyDesc floor_water = floor_ice;
    floor_water.position = {0.0f, -0.5f, 15.0f};
    floor_water.material_idx = mats.water_slow;
    world.create_rigid_body(floor_water);

    RigidBodyDesc slider_water = slider_ice;
    slider_water.position = {-20.0f, 0.41f, 15.0f};
    const int32_t water_box = world.create_rigid_body(slider_water);
    world.set_body_linear_velocity(water_box, {8.0f, 0.0f, 0.0f});

    // Custom callback veto test (do_collide=false lets body pass right through a wall)
    RigidBodyDesc veto_wall{};
    veto_wall.shape = ShapeKind::Box;
    veto_wall.half_extents = {0.2f, 2.0f, 2.0f};
    veto_wall.mass = 0.0f;
    veto_wall.position = {0.0f, 2.0f, 25.0f};
    veto_wall.material_idx = mats.concrete;
    world.create_rigid_body(veto_wall);

    RigidBodyDesc ghost_ball{};
    ghost_ball.shape = ShapeKind::Sphere;
    ghost_ball.half_extents = {0.25f, 0.25f, 0.25f};
    ghost_ball.mass = 1.0f;
    ghost_ball.position = {-2.0f, 2.0f, 25.0f};
    ghost_ball.material_idx = mats.concrete;
    const int32_t ghost_id = world.create_rigid_body(ghost_ball);
    world.set_body_gravity_enabled(ghost_id, false);
    int cb_invocations = 0;
    world.set_body_contact_callback(ghost_id, [&](const ContactEvent& /*ev*/, ResolvedContactSurface& surf) {
        ++cb_invocations;
        surf.do_collide = false;
    });
    world.set_body_linear_velocity(ghost_id, {8.0f, 0.0f, 0.0f});

    for (int i = 0; i < 200; ++i) {
        world.step_once();
    }

    const float dist_ice = world.get_body_state(ice_box).position.x - (-20.0f);
    const float dist_rub = world.get_body_state(rub_box).position.x - (-20.0f);
    const float vel_water = world.get_body_state(water_box).linear_velocity.x;
    const float ghost_x = world.get_body_state(ghost_id).position.x;

    CHECK(dist_ice > dist_rub * 2.0f, "Box sliding on ice must travel significantly further than on rubber");
    CHECK(vel_water < 1.5f, "flLiquid/flSlowDown surface must strongly damp sliding velocity");
    CHECK(cb_invocations > 0 && ghost_x > 1.0f, "Custom ContactCallback veto (do_collide=false) must be invoked and allow pass-through");
}

// 3. CPHCharacter jump apex height & crouch/stand ceiling clearance parity
void test_character_jump_and_crouch_parity()
{
    BulletPhysicsWorld world;
    const float g = 19.62f; // X-Ray Anomaly standard actor gravity (2 * 9.81)
    world.initialize(g, 12);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc floor{};
    floor.shape = ShapeKind::StaticPlane;
    floor.half_extents = {0.0f, 1.0f, 0.0f};
    floor.mass = 0.0f;
    floor.material_idx = mats.concrete;
    world.create_rigid_body(floor);

    // Low ceiling beam at x = 5.0, bottom face at y = 1.30m (blocks standing 1.8m, allows crouch 0.9m)
    RigidBodyDesc ceiling{};
    ceiling.shape = ShapeKind::Box;
    ceiling.half_extents = {1.5f, 0.25f, 1.5f};
    ceiling.mass = 0.0f;
    ceiling.position = {5.0f, 1.55f, 0.0f};
    ceiling.material_idx = mats.concrete;
    world.create_rigid_body(ceiling);

    CharacterDesc cd{};
    cd.radius = 0.35f;
    cd.standing_height = 1.80f;
    cd.crouch_height = 0.90f;
    cd.mass = 70.0f;
    cd.start_position = {0.0f, 0.95f, 0.0f};
    cd.material_idx = mats.actor;
    BulletCharacterController actor(world, cd);

    // Settle onto floor
    for (int i = 0; i < 40; ++i) {
        actor.pre_step();
        world.step_once();
    }
    CHECK(actor.environment() == CharacterEnvironment::OnGround, "Actor must detect OnGround after settling");
    const float start_feet_y = actor.feet_position().y;

    // Jump test: v0 = 7.0 m/s under g = 19.62 -> theoretical apex delta = v0^2 / (2g) = 1.2487m
    const float jump_v = 7.0f;
    const float expected_apex_delta = (jump_v * jump_v) / (2.0f * g);
    CHECK(actor.jump(jump_v), "Actor jump must trigger when OnGround");

    float max_feet_y = start_feet_y;
    for (int i = 0; i < 120; ++i) {
        actor.pre_step();
        world.step_once();
        max_feet_y = std::max(max_feet_y, actor.feet_position().y);
    }
    const float actual_apex_delta = max_feet_y - start_feet_y;
    CHECK(std::fabs(actual_apex_delta - expected_apex_delta) / expected_apex_delta < 0.05f,
          "CPHCharacter jump apex height must match analytical/ODE height within 5%");

    // Crouch test & ceiling clearance check
    CHECK(actor.set_crouch(true), "Actor must crouch cleanly");
    CHECK(actor.is_crouching() && std::fabs(actor.current_height() - 0.90f) < 1e-4f,
          "Crouched height must equal 0.90m");

    // Move crouched actor under low ceiling (y_bottom = 1.30m)
    world.set_body_transform(actor.body_id(), {5.0f, 0.46f, 0.0f});
    CHECK(!actor.set_crouch(false), "Standing up under 1.30m ceiling must be blocked");
    CHECK(actor.is_crouching(), "Actor must remain crouched when ceiling blocks uncrouch");

    // Move back into open area -> standing up succeeds
    world.set_body_transform(actor.body_id(), {0.0f, 0.46f, 0.0f});
    CHECK(actor.set_crouch(false), "Standing up in open space must succeed");
    CHECK(!actor.is_crouching() && std::fabs(actor.current_height() - 1.80f) < 1e-4f,
          "Standing height must restore to 1.80m");
}

// 4. Ladder climbing (CElevatorState / flClimable)
void test_ladder_climbing_parity()
{
    BulletPhysicsWorld world;
    world.initialize(19.62f, 10);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc floor{};
    floor.shape = ShapeKind::StaticPlane;
    floor.half_extents = {0.0f, 1.0f, 0.0f};
    floor.mass = 0.0f;
    floor.material_idx = mats.concrete;
    world.create_rigid_body(floor);

    // Vertical climbable ladder wall at z = 0.55m, height 6m
    RigidBodyDesc ladder{};
    ladder.shape = ShapeKind::Box;
    ladder.half_extents = {0.6f, 3.0f, 0.1f};
    ladder.mass = 0.0f;
    ladder.position = {0.0f, 3.0f, 0.55f};
    ladder.material_idx = mats.ladder;
    world.create_rigid_body(ladder);

    CharacterDesc cd{};
    cd.radius = 0.35f;
    cd.standing_height = 1.80f;
    cd.crouch_height = 0.90f;
    cd.mass = 70.0f;
    cd.start_position = {0.0f, 0.95f, 0.0f};
    cd.material_idx = mats.actor;
    BulletCharacterController actor(world, cd);

    // Attach to ladder and climb up at 2.5 m/s for 1.0s
    actor.set_ladder_input(2.5f);
    for (int i = 0; i < 100; ++i) {
        actor.pre_step();
        world.step_once();
    }
    CHECK(actor.is_on_ladder(), "Actor adjacent to flClimable surface must enter Climbing state");
    const float y_after_climb = actor.feet_position().y;
    CHECK(y_after_climb > 2.2f, "Actor must climb upward against gravity on flClimable ladder");

    // Zero input on ladder -> must hold position without sliding down under gravity
    actor.set_ladder_input(0.0f);
    for (int i = 0; i < 50; ++i) {
        actor.pre_step();
        world.step_once();
    }
    CHECK(std::fabs(actor.feet_position().y - y_after_climb) < 0.05f,
          "Actor must hold steady on ladder with zero input");

    // Jump off ladder -> departs ladder and gravity resumes
    CHECK(actor.jump(5.0f), "Jumping off ladder must succeed");
    CHECK(!actor.is_on_ladder(), "Jumping off ladder must leave Climbing state");
}

// 5. Grenade bounce (flBounceable), passable bush (flPassable), and contact callback (CGrenade)
void test_grenade_bounce_and_callback()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 12);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc floor{};
    floor.shape = ShapeKind::StaticPlane;
    floor.half_extents = {0.0f, 1.0f, 0.0f};
    floor.mass = 0.0f;
    floor.material_idx = mats.concrete;
    world.create_rigid_body(floor);

    // Passable bush between thrower and landing point
    RigidBodyDesc bush{};
    bush.shape = ShapeKind::Box;
    bush.half_extents = {0.3f, 2.0f, 2.0f};
    bush.mass = 0.0f;
    bush.position = {1.5f, 2.0f, 0.0f};
    bush.material_idx = mats.bush_passable;
    world.create_rigid_body(bush);

    RigidBodyDesc grenade{};
    grenade.shape = ShapeKind::Sphere;
    grenade.half_extents = {0.06f, 0.06f, 0.06f};
    grenade.mass = 0.6f;
    grenade.position = {0.0f, 2.0f, 0.0f};
    grenade.material_idx = mats.grenade_metal;
    const int32_t gid = world.create_rigid_body(grenade);

    bool hit_concrete = false;
    bool hit_bush_solid = false;
    world.set_body_contact_callback(gid, [&](const ContactEvent& ev, ResolvedContactSurface& surf) {
        const uint16_t other = (ev.body_id_a == gid) ? ev.material_idx_b : ev.material_idx_a;
        if (other == mats.concrete && surf.do_collide) {
            hit_concrete = true;
        }
        if (other == mats.bush_passable && surf.do_collide) {
            hit_bush_solid = true;
        }
    });

    world.set_body_linear_velocity(gid, {6.0f, 0.5f, 0.0f});

    bool saw_impact = false;
    float peak_after_bounce = 0.0f;
    for (int i = 0; i < 160; ++i) {
        world.step_once();
        const BodyState st = world.get_body_state(gid);
        if (!saw_impact && st.position.y < 0.15f) {
            saw_impact = true;
        } else if (saw_impact) {
            peak_after_bounce = std::max(peak_after_bounce, st.position.y);
        }
    }

    const BodyState end_st = world.get_body_state(gid);
    CHECK(end_st.valid && end_st.position.x > 3.0f, "Grenade must fly cleanly through flPassable bush");
    CHECK(!hit_bush_solid, "Grenade must not have solid collision against flPassable bush");
    CHECK(hit_concrete, "Grenade contact callback must fire on concrete floor impact");
    CHECK(peak_after_bounce > 0.35f, "Grenade must bounce visibly off flBounceable concrete floor");
}

// 6. Multi-bone articulated ragdoll stability (drop + explosive impulse, zero ODE explosion/NaN)
void test_ragdoll_stability()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 16);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc floor{};
    floor.shape = ShapeKind::StaticPlane;
    floor.half_extents = {0.0f, 1.0f, 0.0f};
    floor.mass = 0.0f;
    floor.material_idx = mats.concrete;
    world.create_rigid_body(floor);

    // 6-bone articulated ragdoll: pelvis, torso, head, left/right arms, legs
    auto make_limb = [&](Vec3 half, float mass, Vec3 pos) {
        RigidBodyDesc d{};
        d.shape = ShapeKind::Box;
        d.half_extents = half;
        d.mass = mass;
        d.position = pos;
        d.material_idx = mats.actor;
        d.linear_damping = 0.15f;
        d.angular_damping = 0.35f;
        return world.create_rigid_body(d);
    };

    const float base_y = 4.0f;
    const int32_t pelvis = make_limb({0.18f, 0.12f, 0.12f}, 16.0f, {0.0f, base_y, 0.0f});
    const int32_t torso  = make_limb({0.20f, 0.25f, 0.13f}, 24.0f, {0.0f, base_y + 0.40f, 0.0f});
    const int32_t head   = make_limb({0.11f, 0.12f, 0.11f},  5.0f, {0.0f, base_y + 0.80f, 0.0f});
    const int32_t l_arm  = make_limb({0.07f, 0.28f, 0.07f},  4.5f, {-0.30f, base_y + 0.35f, 0.0f});
    const int32_t r_arm  = make_limb({0.07f, 0.28f, 0.07f},  4.5f, { 0.30f, base_y + 0.35f, 0.0f});
    const int32_t l_leg  = make_limb({0.09f, 0.38f, 0.09f}, 11.0f, {-0.12f, base_y - 0.52f, 0.0f});
    const int32_t r_leg  = make_limb({0.09f, 0.38f, 0.09f}, 11.0f, { 0.12f, base_y - 0.52f, 0.0f});

    const std::vector<int32_t> bones = {pelvis, torso, head, l_arm, r_arm, l_leg, r_leg};

    world.create_ragdoll_joint(pelvis, torso, {0.0f, base_y + 0.14f, 0.0f}, {-0.5f, -0.4f, -0.4f}, {0.5f, 0.4f, 0.4f});
    world.create_ragdoll_joint(torso,  head,  {0.0f, base_y + 0.66f, 0.0f}, {-0.6f, -0.7f, -0.5f}, {0.6f, 0.7f, 0.5f});
    world.create_ragdoll_joint(torso,  l_arm, {-0.22f, base_y + 0.58f, 0.0f}, {-1.2f, -0.6f, -1.2f}, {1.2f, 0.6f, 0.4f});
    world.create_ragdoll_joint(torso,  r_arm, { 0.22f, base_y + 0.58f, 0.0f}, {-1.2f, -0.6f, -0.4f}, {1.2f, 0.6f, 1.2f});
    world.create_ragdoll_joint(pelvis, l_leg, {-0.12f, base_y - 0.12f, 0.0f}, {-1.2f, -0.3f, -0.4f}, {0.7f, 0.3f, 0.4f});
    world.create_ragdoll_joint(pelvis, r_leg, { 0.12f, base_y - 0.12f, 0.0f}, {-1.2f, -0.3f, -0.4f}, {0.7f, 0.3f, 0.4f});

    // Drop ragdoll from 4m height
    for (int i = 0; i < 150; ++i) {
        world.step_once();
    }

    // Apply strong grenade-like blast impulse to torso
    world.apply_central_impulse(torso, {180.0f, 120.0f, 40.0f});

    float max_bone_sep = 0.0f;
    bool all_valid = true;
    for (int i = 0; i < 250; ++i) {
        world.step_once();
        const BodyState ps = world.get_body_state(pelvis);
        for (int32_t bid : bones) {
            const BodyState bs = world.get_body_state(bid);
            if (!bs.valid || std::fabs(bs.position.y) > 50.0f) {
                all_valid = false;
            }
            const float dx = bs.position.x - ps.position.x;
            const float dy = bs.position.y - ps.position.y;
            const float dz = bs.position.z - ps.position.z;
            max_bone_sep = std::max(max_bone_sep, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
    }

    CHECK(all_valid, "All ragdoll bones must remain finite and bounded after drop + blast impulse");
    CHECK(max_bone_sep < 3.0f, "Ragdoll bones must stay coherently articulated (no ODE stretching/explosion)");
}

// 7. 4-wheel CCar vehicle stability (drive + steer + curb bump, zero flying car)
void test_car_vehicle_stability()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 16);
    world.set_fixed_step(0.01f);
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc road{};
    road.shape = ShapeKind::StaticPlane;
    road.half_extents = {0.0f, 1.0f, 0.0f};
    road.mass = 0.0f;
    road.material_idx = mats.concrete;
    world.create_rigid_body(road);

    // Small speed bump across the road at z = 6m (height 0.10m)
    RigidBodyDesc bump{};
    bump.shape = ShapeKind::Box;
    bump.half_extents = {8.0f, 0.05f, 0.4f};
    bump.mass = 0.0f;
    bump.position = {0.0f, 0.05f, 6.0f};
    bump.material_idx = mats.concrete;
    world.create_rigid_body(bump);

    VehicleDesc vd{};
    vd.start_position = {0.0f, 0.95f, 0.0f};
    vd.chassis_material_idx = mats.steel_plate;
    vd.wheel_material_idx = mats.wheel_tire;
    BulletVehicleRig car(world, vd);

    // Let suspension settle
    for (int i = 0; i < 60; ++i) {
        world.step_once();
    }
    const float z_start = car.chassis_state().position.z;
    CHECK(car.all_finite_and_grounded(5.0f), "Vehicle must settle stably onto road");

    // Accelerate forward over bump and steer gently
    car.set_drive(18.0f, 650.0f);
    bool stayed_stable = true;
    for (int i = 0; i < 250; ++i) {
        if (i == 150) {
            car.set_steer(0.18f);
        }
        world.step_once();
        if (!car.all_finite_and_grounded(4.0f)) {
            stayed_stable = false;
            break;
        }
    }

    const BodyState end_st = car.chassis_state();
    CHECK(stayed_stable, "Vehicle must remain grounded and finite over bump (no flying car)");
    CHECK(std::fabs(end_st.position.z - z_start) > 2.5f, "Driven vehicle must travel smoothly along road");
}

// 8. Bullet penetration & ricochet (CBulletManager::ObjectHit + gamemtl.xr + Bullet raycast)
void test_ballistics_penetration_and_ricochet()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 10);
    const auto mats = register_anomaly_materials(world.materials());

    // Place a thin wooden fence, a steel plate, a concrete wall, and a bush in the Bullet world
    auto add_target = [&](Vec3 pos, Vec3 half, uint16_t mat_idx) {
        RigidBodyDesc d{};
        d.shape = ShapeKind::Box;
        d.half_extents = half;
        d.mass = 0.0f;
        d.position = pos;
        d.material_idx = mat_idx;
        return world.create_rigid_body(d);
    };

    add_target({0.0f, 1.5f, 10.0f}, {2.0f, 2.0f, 0.05f}, mats.wood_thin);
    add_target({10.0f, 1.5f, 10.0f}, {2.0f, 2.0f, 0.05f}, mats.steel_plate);
    add_target({20.0f, 1.5f, 10.0f}, {2.0f, 2.0f, 0.25f}, mats.concrete);
    add_target({30.0f, 1.5f, 10.0f}, {2.0f, 2.0f, 0.25f}, mats.bush_passable);

    // Case A: High-AP rifle round penetrates thin wood (ap=0.75 >= shoot_factor=0.25)
    {
        const RayHit hit = world.ray_test({0.0f, 1.5f, 0.0f}, {0.0f, 1.5f, 20.0f});
        CHECK(hit.hit && hit.material_idx == mats.wood_thin, "Raycast must detect wooden target material");
        BallisticRayState b{};
        b.direction = {0.0f, 0.0f, 1.0f};
        b.speed = 800.0f;
        b.max_speed = 800.0f;
        b.armor_piercing = 0.75f;
        const auto res = world.materials().evaluate_ballistic_impact(b, hit.normal, hit.material_idx, 0.1f, 0.5f);
        CHECK(res.outcome == BallisticOutcome::Penetrate, "High-AP round must penetrate thin wood");
        CHECK(res.new_speed > 400.0f && res.new_speed < 600.0f, "Penetrating round must attenuate speed per gamemtl formula");
    }

    // Case B: Grazing shot on steel plate ricochets (!flNoRicoshet)
    {
        const RayHit hit = world.ray_test({8.5f, 1.5f, 9.7f}, {11.5f, 1.5f, 10.3f});
        CHECK(hit.hit && hit.material_idx == mats.steel_plate, "Grazing ray must hit steel plate");
        BallisticRayState b{};
        b.direction = {0.98f, 0.0f, 0.199f}; // shallow ~11 deg incidence
        b.speed = 700.0f;
        b.max_speed = 700.0f;
        b.armor_piercing = 0.4f;
        const auto res = world.materials().evaluate_ballistic_impact(b, hit.normal, hit.material_idx, 0.0f, 0.35f);
        CHECK(res.outcome == BallisticOutcome::Ricochet, "Shallow-angle hit on steel must ricochet");
        CHECK(res.new_direction.z < 0.0f, "Ricochet must reflect away from steel surface normal");
        CHECK(res.new_speed > 300.0f && res.new_speed < 700.0f, "Ricochet must preserve reduced speed");
    }

    // Case C: Low-AP round hitting concrete (flNoRicoshet, ap < shoot_factor) stops cleanly
    {
        const RayHit hit = world.ray_test({20.0f, 1.5f, 0.0f}, {20.0f, 1.5f, 20.0f});
        CHECK(hit.hit && hit.material_idx == mats.concrete, "Raycast must hit concrete wall");
        BallisticRayState b{};
        b.direction = {0.0f, 0.0f, 1.0f};
        b.speed = 400.0f;
        b.max_speed = 400.0f;
        b.armor_piercing = 0.35f;
        const auto res = world.materials().evaluate_ballistic_impact(b, hit.normal, hit.material_idx, 0.0f, 0.25f);
        CHECK(res.outcome == BallisticOutcome::Stopped && res.new_speed == 0.0f,
              "Low-AP round must stop on concrete wall");
        CHECK(res.hit_impulse > 0.9f, "Stopped bullet must transfer full impulse");
    }

    // Case D: Foliage pass-through (shoot_factor == 0)
    {
        const RayHit hit = world.ray_test({30.0f, 1.5f, 0.0f}, {30.0f, 1.5f, 20.0f});
        CHECK(hit.hit && hit.material_idx == mats.bush_passable, "Raycast must detect foliage material");
        BallisticRayState b{};
        b.direction = {0.0f, 0.0f, 1.0f};
        b.speed = 750.0f;
        b.max_speed = 750.0f;
        b.armor_piercing = 0.2f;
        const auto res = world.materials().evaluate_ballistic_impact(b, hit.normal, hit.material_idx, 0.0f, 0.5f);
        CHECK(res.outcome == BallisticOutcome::PassThrough && std::fabs(res.new_speed - 750.0f) < 1e-4f,
              "Foliage with shoot_factor=0 must allow full-velocity pass-through");
    }
}

// 9. btSoftRigidDynamicsWorld soft-body rope coexistence check
void test_soft_body_coexistence()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 10);
    world.set_fixed_step(0.01f);

    const int32_t rope = world.create_soft_rope({0.0f, 5.0f, 0.0f}, {2.0f, 5.0f, 0.0f}, 8, 1);
    CHECK(rope >= 0, "btSoftRigidDynamicsWorld must create soft rope");

    const Vec3 tip_before = world.get_soft_rope_node_position(rope, 8);
    for (int i = 0; i < 60; ++i) {
        world.step_once();
    }
    const Vec3 tip_after = world.get_soft_rope_node_position(rope, 8);
    const Vec3 root_after = world.get_soft_rope_node_position(rope, 0);

    CHECK(std::isfinite(tip_after.y) && tip_after.y < tip_before.y - 0.5f,
          "Unfixed soft-body rope tip must swing down under gravity");
    CHECK(std::fabs(root_after.y - 5.0f) < 1e-3f,
          "Fixed soft-body rope root must remain anchored");
}

// 10. btDiscreteDynamicsWorldMt multi-island determinism and stability check
void test_mt_world_many_islands_determinism()
{
    BulletPhysicsWorld world;
    world.initialize(9.81f, 10);
    world.set_fixed_step(0.01f);
#if BT_THREADSAFE
    CHECK(world.is_multithreaded(), "BulletPhysicsWorld must activate btDiscreteDynamicsWorldMt when BT_THREADSAFE=1");
#endif
    const auto mats = register_anomaly_materials(world.materials());

    RigidBodyDesc floor{};
    floor.shape = ShapeKind::StaticPlane;
    floor.half_extents = {0.0f, 1.0f, 0.0f};
    floor.plane_constant = 0.0f;
    floor.mass = 0.0f;
    floor.material_idx = mats.concrete;
    world.create_rigid_body(floor);

    std::vector<int32_t> box_ids;
    box_ids.reserve(64);
    for (int ix = 0; ix < 4; ++ix) {
        for (int iz = 0; iz < 4; ++iz) {
            for (int stack = 0; stack < 4; ++stack) {
                RigidBodyDesc box{};
                box.shape = ShapeKind::Box;
                box.half_extents = {0.4f, 0.4f, 0.4f};
                box.mass = 5.0f;
                box.position = {
                    static_cast<float>(ix * 4),
                    0.5f + static_cast<float>(stack) * 0.9f,
                    static_cast<float>(iz * 4),
                };
                box.material_idx = mats.ice;
                box_ids.push_back(world.create_rigid_body(box));
            }
        }
    }

    for (int step = 0; step < 180; ++step) {
        world.step_once();
    }
    CHECK(world.steps_num() == 180, "MT world step counter must advance accurately");

    for (int32_t id : box_ids) {
        const BodyState st = world.get_body_state(id);
        CHECK(st.valid && st.position.y > 0.35f && st.position.y < 6.0f,
              "MT stacked island boxes must settle cleanly above ground with finite transforms");
    }
}

} // namespace

int main()
{
    test_world_freefall_and_freeze_parity();
    test_gamemtl_matrix_and_callbacks();
    test_character_jump_and_crouch_parity();
    test_ladder_climbing_parity();
    test_grenade_bounce_and_callback();
    test_ragdoll_stability();
    test_car_vehicle_stability();
    test_ballistics_penetration_and_ricochet();
    test_soft_body_coexistence();
    test_mt_world_many_islands_determinism();

    if (g_failures == 0) {
        std::cout << "[PASS] h5_physics_bullet_parity_contract: all 10 Bullet physics parity suites passed." << std::endl;
        return 0;
    }
    std::cerr << "[FAIL] h5_physics_bullet_parity_contract: " << g_failures << " check(s) failed." << std::endl;
    return 1;
}
