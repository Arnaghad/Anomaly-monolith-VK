#pragma once

#include "bullet_material_matrix.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

class btBroadphaseInterface;
class btCollisionConfiguration;
class btCollisionDispatcher;
class btCollisionShape;
class btConstraintSolver;
class btConstraintSolverPoolMt;
class btDiscreteDynamicsWorld;
class btRigidBody;
class btSoftBody;
class btSoftRigidDynamicsWorld;
class btTriangleIndexVertexArray;
class btTypedConstraint;
struct btOverlapFilterCallback;
struct btSoftBodyWorldInfo;

namespace xray::physics::bullet {

// Acquires/initializes the process-wide Bullet MT task scheduler (capped to 2..4 worker threads).
// Returns the active thread count (>= 1).
int acquire_bullet_task_scheduler();
void release_bullet_task_scheduler();

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

struct BodyState {
    Vec3 position{};
    Quat rotation{};
    Vec3 linear_velocity{};
    Vec3 angular_velocity{};
    bool active = false;
    bool valid = true;
};

enum class ShapeKind : uint8_t {
    Box,
    Sphere,
    CapsuleY,
    CylinderY,
    StaticPlane,
    StaticTriangleMesh,
};

struct RigidBodyDesc {
    ShapeKind shape = ShapeKind::Box;
    Vec3 half_extents{0.5f, 0.5f, 0.5f}; // Box: half extents; Sphere: x=radius; Capsule/Cylinder: x=radius, y=height; Plane: normal, z=constant in plane_constant
    float plane_constant = 0.0f;
    float mass = 1.0f; // 0 = static
    Vec3 position{};
    Quat rotation{};
    uint16_t material_idx = 0;
    float linear_damping = 0.0f;
    float angular_damping = 0.0f;
    bool lock_rotation = false;
    bool disable_deactivation = false;
    // Optional static triangle mesh data (copied internally)
    std::vector<Vec3> mesh_vertices;
    std::vector<uint32_t> mesh_indices;
};

struct RayHit {
    bool hit = false;
    int32_t body_id = -1;
    uint16_t material_idx = 0;
    float distance = 0.0f;
    Vec3 point{};
    Vec3 normal{};
};

enum class CharacterEnvironment : uint8_t {
    OnGround = 0,
    AtWall   = 1,
    InAir    = 2,
};

enum class LadderState : uint8_t {
    None     = 0,
    Climbing = 1,
    Depart   = 2,
};

struct CharacterDesc {
    float radius = 0.35f;
    float standing_height = 1.80f;
    float crouch_height = 0.90f;
    float mass = 70.0f;
    Vec3 start_position{0.0f, 1.0f, 0.0f};
    uint16_t material_idx = 0;
};

struct VehicleDesc {
    Vec3 chassis_half_extents{0.9f, 0.35f, 1.8f};
    float chassis_mass = 1200.0f;
    float wheel_radius = 0.38f;
    float wheel_width = 0.25f;
    float wheel_mass = 25.0f;
    float suspension_stiffness = 28000.0f;
    float suspension_damping = 2400.0f;
    float suspension_travel = 0.25f;
    float wheel_friction_factor = 1.35f;
    Vec3 start_position{0.0f, 1.0f, 0.0f};
    uint16_t chassis_material_idx = 0;
    uint16_t wheel_material_idx = 0;
};

class BulletPhysicsWorld {
public:
    static constexpr float kDefaultGravity = 9.81f;
    static constexpr float kDefaultFixedStep = 0.01f;
    static constexpr float kDefaultLinearSpeedLimit = 150.0f;
    static constexpr float kDefaultAngularSpeedLimit = 60.0f;

    BulletPhysicsWorld();
    ~BulletPhysicsWorld();

    BulletPhysicsWorld(const BulletPhysicsWorld&) = delete;
    BulletPhysicsWorld& operator=(const BulletPhysicsWorld&) = delete;

    void initialize(float gravity = kDefaultGravity, int solver_iterations = 10);
    void shutdown();

    void set_gravity(float g);
    float gravity() const noexcept { return m_gravity; }

    void set_fixed_step(float step) noexcept;
    float fixed_step() const noexcept { return m_fixed_step; }

    void set_solver_iterations(int iterations);
    void set_velocity_limits(float max_linear, float max_angular) noexcept;

    void freeze() noexcept { m_frozen = true; }
    void unfreeze() noexcept { m_frozen = false; }
    bool is_frozen() const noexcept { return m_frozen; }

    uint64_t steps_num() const noexcept { return m_steps_num; }

    GameMaterialMatrix& materials() noexcept { return m_materials; }
    const GameMaterialMatrix& materials() const noexcept { return m_materials; }

    // Fixed-step advance (executes exact substeps of m_fixed_step)
    void step(float dt, int max_substeps = 10);
    void step_once();

    // Rigid bodies
    int32_t create_rigid_body(const RigidBodyDesc& desc);
    void destroy_rigid_body(int32_t body_id);
    BodyState get_body_state(int32_t body_id) const;
    void set_body_transform(int32_t body_id, const Vec3& pos, const Quat& rot = {});
    void set_body_linear_velocity(int32_t body_id, const Vec3& vel);
    void set_body_angular_velocity(int32_t body_id, const Vec3& vel);
    void apply_central_impulse(int32_t body_id, const Vec3& impulse);
    void apply_central_force(int32_t body_id, const Vec3& force);
    void set_body_material(int32_t body_id, uint16_t material_idx);
    void set_body_contact_callback(int32_t body_id, ContactCallback cb);
    void set_body_collision_enabled(int32_t body_id, bool enabled);
    void set_body_gravity_enabled(int32_t body_id, bool enabled);
    void resize_capsule_body(int32_t body_id, float radius, float total_height);

    // Joints / constraints
    int32_t create_ball_joint(int32_t body_a, int32_t body_b, const Vec3& pivot_world);
    int32_t create_hinge_joint(
        int32_t body_a,
        int32_t body_b,
        const Vec3& pivot_world,
        const Vec3& axis_world,
        float low_limit = 1.0f,
        float high_limit = -1.0f);
    int32_t create_ragdoll_joint(
        int32_t body_a,
        int32_t body_b,
        const Vec3& pivot_world,
        const Vec3& angular_lower_limit,
        const Vec3& angular_upper_limit,
        float damping = 12.0f);
    int32_t create_hinge2_wheel_joint(
        int32_t chassis_body,
        int32_t wheel_body,
        const Vec3& anchor_world,
        const Vec3& steer_axis,
        const Vec3& wheel_axis,
        float suspension_stiffness,
        float suspension_damping,
        float suspension_lower = -0.25f,
        float suspension_upper = 0.15f);
    void set_hinge2_drive(int32_t joint_id, float target_angular_vel, float max_motor_force);
    void set_hinge2_steer(int32_t joint_id, float target_angle_rad, float max_motor_force = 2000.0f);
    void set_hinge_motor(int32_t joint_id, float target_velocity, float max_impulse);

    // Soft bodies (btSoftRigidDynamicsWorld)
    int32_t create_soft_rope(const Vec3& from, const Vec3& to, int segments, int fixeds = 1);
    Vec3 get_soft_rope_node_position(int32_t soft_id, int node_idx) const;

    // Ray queries
    RayHit ray_test(const Vec3& from, const Vec3& to, int32_t ignore_body_id = -1) const;

    // Raw Bullet world access for advanced integration
    btDiscreteDynamicsWorld* bt_world() const noexcept { return m_world.get(); }
    btSoftRigidDynamicsWorld* bt_soft_world() const noexcept { return m_soft_world; }
    bool is_multithreaded() const noexcept { return m_mt_active; }

    // Internal hooks invoked by Bullet callbacks
    bool handle_broadphase_filter(const void* proxy0_obj, const void* proxy1_obj) const;
    bool handle_contact_added(
        void* manifold_point,
        const void* col_obj0,
        const void* col_obj1);
    void handle_near_callback(void* collision_pair, void* dispatcher, const void* dispatch_info);
    void handle_internal_tick(float time_step);

private:
    struct BodyRecord {
        int32_t id = -1;
        BulletPhysicsWorld* owner = nullptr;
        uint16_t material_idx = 0;
        bool collision_enabled = true;
        bool gravity_enabled = true;
        ContactCallback contact_callback;
        std::unique_ptr<btCollisionShape> shape;
        std::unique_ptr<btTriangleIndexVertexArray> mesh_interface;
        std::vector<float> mesh_vertex_storage;
        std::vector<int> mesh_index_storage;
        std::unique_ptr<btRigidBody> body;
    };

    BodyRecord* find_body(int32_t body_id);
    const BodyRecord* find_body(int32_t body_id) const;
    void ensure_soft_world();
    void configure_world();
    void sanitize_bodies();

    GameMaterialMatrix m_materials;
    std::unique_ptr<btSoftBodyWorldInfo> m_soft_info;
    std::unique_ptr<btCollisionConfiguration> m_collision_config;
    std::unique_ptr<btCollisionDispatcher> m_dispatcher;
    std::unique_ptr<btBroadphaseInterface> m_broadphase;
    std::unique_ptr<btConstraintSolverPoolMt> m_solver_pool;
    std::unique_ptr<btConstraintSolver> m_solver;
    std::unique_ptr<btOverlapFilterCallback> m_filter_callback;
    std::unique_ptr<btDiscreteDynamicsWorld> m_world;
    btSoftRigidDynamicsWorld* m_soft_world = nullptr;

    std::vector<std::unique_ptr<BodyRecord>> m_bodies;
    std::vector<std::unique_ptr<btTypedConstraint>> m_constraints;
    std::vector<btSoftBody*> m_soft_bodies;

    float m_gravity = kDefaultGravity;
    float m_fixed_step = kDefaultFixedStep;
    float m_max_linear_speed = kDefaultLinearSpeedLimit;
    float m_max_angular_speed = kDefaultAngularSpeedLimit;
    int m_solver_iterations = 10;
    bool m_frozen = false;
    bool m_mt_active = false;
    bool m_scheduler_acquired = false;
    uint64_t m_steps_num = 0;
    mutable std::mutex m_contact_cb_mutex;
};

// CPHCharacter / CPHSimpleCharacter + CElevatorState parity wrapper over BulletPhysicsWorld
class BulletCharacterController {
public:
    BulletCharacterController(BulletPhysicsWorld& world, const CharacterDesc& desc);
    ~BulletCharacterController();

    int32_t body_id() const noexcept { return m_body_id; }
    float current_height() const noexcept { return m_current_height; }
    bool is_crouching() const noexcept { return m_crouching; }
    CharacterEnvironment environment() const noexcept { return m_env; }
    LadderState ladder_state() const noexcept { return m_ladder_state; }
    bool is_on_ladder() const noexcept { return m_ladder_state == LadderState::Climbing; }

    Vec3 feet_position() const;
    Vec3 center_position() const;
    Vec3 velocity() const;

    // Resize character box (crouch / stand). Standing up checks ceiling clearance first.
    bool set_crouch(bool crouch);

    // Apply X-Ray style horizontal movement control velocity
    void set_desired_move(float vx, float vz);

    // Jump with exact vertical launch velocity (if OnGround or departing ladder)
    bool jump(float jump_speed);

    // Ladder climbing control (-1..+1 vertical input)
    void set_ladder_input(float climb_speed);
    void depart_ladder();

    // Update environment / ladder contact state (call before each world.step_once())
    void pre_step();

private:
    bool has_headroom_for_standing() const;
    bool detect_ground() const;
    bool detect_ladder_surface() const;

    BulletPhysicsWorld& m_world;
    CharacterDesc m_desc;
    int32_t m_body_id = -1;
    float m_current_height = 1.80f;
    bool m_crouching = false;
    CharacterEnvironment m_env = CharacterEnvironment::InAir;
    LadderState m_ladder_state = LadderState::None;
    float m_desired_vx = 0.0f;
    float m_desired_vz = 0.0f;
    float m_ladder_climb_speed = 0.0f;
    bool m_ladder_depart_cooldown = false;
};

// CCar 4-wheel btHinge2Constraint vehicle rig over BulletPhysicsWorld
class BulletVehicleRig {
public:
    BulletVehicleRig(BulletPhysicsWorld& world, const VehicleDesc& desc);
    ~BulletVehicleRig();

    int32_t chassis_body_id() const noexcept { return m_chassis_id; }
    int32_t wheel_body_id(int idx) const noexcept { return (idx >= 0 && idx < 4) ? m_wheel_ids[idx] : -1; }

    void set_drive(float wheel_angular_vel, float max_torque);
    void set_steer(float steer_angle_rad);

    BodyState chassis_state() const;
    bool all_finite_and_grounded(float max_abs_y = 20.0f) const;

private:
    BulletPhysicsWorld& m_world;
    int32_t m_chassis_id = -1;
    int32_t m_wheel_ids[4] = {-1, -1, -1, -1};
    int32_t m_joint_ids[4] = {-1, -1, -1, -1};
};

} // namespace xray::physics::bullet
