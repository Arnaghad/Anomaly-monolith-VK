#include "bullet_physics_world.h"

#include <btBulletDynamicsCommon.h>
#include <BulletCollision/CollisionDispatch/btCollisionDispatcherMt.h>
#include <BulletDynamics/ConstraintSolver/btGeneric6DofSpring2Constraint.h>
#include <BulletDynamics/ConstraintSolver/btHinge2Constraint.h>
#include <BulletDynamics/ConstraintSolver/btSequentialImpulseConstraintSolverMt.h>
#include <BulletDynamics/Dynamics/btDiscreteDynamicsWorldMt.h>
#include <BulletSoftBody/btSoftBodyHelpers.h>
#include <BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h>
#include <BulletSoftBody/btSoftRigidDynamicsWorld.h>
#include <LinearMath/btThreads.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

namespace xray::physics::bullet {

namespace {

std::mutex g_scheduler_mutex;
int g_scheduler_refcount = 0;
btITaskScheduler* g_owned_scheduler = nullptr;

} // namespace

int acquire_bullet_task_scheduler()
{
    std::lock_guard<std::mutex> lock(g_scheduler_mutex);
    if (g_scheduler_refcount == 0 && btGetTaskScheduler() == nullptr) {
        btITaskScheduler* ts = btCreateDefaultTaskScheduler();
        if (ts) {
            const int max_threads = std::max(1, ts->getMaxNumThreads());
            const int desired = std::min(max_threads, std::clamp(max_threads / 2, 2, 4));
            ts->setNumThreads(desired);
            btSetTaskScheduler(ts);
            g_owned_scheduler = ts;
        }
    }
    ++g_scheduler_refcount;
    btITaskScheduler* active = btGetTaskScheduler();
    return active ? std::max(1, active->getNumThreads()) : 1;
}

void release_bullet_task_scheduler()
{
    std::lock_guard<std::mutex> lock(g_scheduler_mutex);
    if (g_scheduler_refcount <= 0) {
        g_scheduler_refcount = 0;
        return;
    }
    --g_scheduler_refcount;
    if (g_scheduler_refcount == 0 && g_owned_scheduler != nullptr) {
        if (btGetTaskScheduler() == g_owned_scheduler) {
            btSetTaskScheduler(nullptr);
        }
        delete g_owned_scheduler;
        g_owned_scheduler = nullptr;
    }
}

namespace {

inline btVector3 to_bt(const Vec3& v) noexcept
{
    return btVector3(v.x, v.y, v.z);
}

inline Vec3 from_bt(const btVector3& v) noexcept
{
    return {static_cast<float>(v.x()), static_cast<float>(v.y()), static_cast<float>(v.z())};
}

inline btQuaternion to_bt(const Quat& q) noexcept
{
    btQuaternion bq(q.x, q.y, q.z, q.w);
    if (bq.length2() < 1e-12f) {
        return btQuaternion::getIdentity();
    }
    bq.normalize();
    return bq;
}

inline Quat from_bt(const btQuaternion& q) noexcept
{
    return {static_cast<float>(q.x()), static_cast<float>(q.y()),
            static_cast<float>(q.z()), static_cast<float>(q.w())};
}

inline bool is_finite_vec(const btVector3& v) noexcept
{
    return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}

inline bool is_finite_quat(const btQuaternion& q) noexcept
{
    return std::isfinite(q.x()) && std::isfinite(q.y()) &&
           std::isfinite(q.z()) && std::isfinite(q.w());
}

struct MaterialOverlapFilterCallback final : btOverlapFilterCallback {
    BulletPhysicsWorld* owner = nullptr;

    explicit MaterialOverlapFilterCallback(BulletPhysicsWorld* w) : owner(w) {}

    bool needBroadphaseCollision(btBroadphaseProxy* proxy0, btBroadphaseProxy* proxy1) const override
    {
        if (!proxy0 || !proxy1) {
            return false;
        }
        bool collides = (proxy0->m_collisionFilterGroup & proxy1->m_collisionFilterMask) != 0;
        collides = collides && ((proxy1->m_collisionFilterGroup & proxy0->m_collisionFilterMask) != 0);
        if (!collides) {
            return false;
        }
        if (owner) {
            return owner->handle_broadphase_filter(proxy0->m_clientObject, proxy1->m_clientObject);
        }
        return true;
    }
};

bool global_contact_added_callback(
    btManifoldPoint& cp,
    const btCollisionObjectWrapper* colObj0Wrap,
    int /*partId0*/,
    int /*index0*/,
    const btCollisionObjectWrapper* colObj1Wrap,
    int /*partId1*/,
    int /*index1*/)
{
    if (!colObj0Wrap || !colObj1Wrap) {
        return false;
    }
    const btCollisionObject* obj0 = colObj0Wrap->getCollisionObject();
    const btCollisionObject* obj1 = colObj1Wrap->getCollisionObject();
    if (!obj0 || !obj1) {
        return false;
    }

    // Both objects carry BodyRecord* in userPointer if managed by BulletPhysicsWorld.
    // Delegate to the owning BulletPhysicsWorld.
    auto* ptr0 = obj0->getUserPointer();
    auto* ptr1 = obj1->getUserPointer();
    // We store BulletPhysicsWorld* inside BodyRecord at offset 8? No — use static helper cleanly via a small struct header.
    (void)ptr0;
    (void)ptr1;
    // Resolved via BulletPhysicsWorld::handle_contact_added wrapper installed below.
    return false;
}

} // namespace

// Helper trampoline inside namespace so it has access to BulletPhysicsWorld::BodyRecord via public user-pointer convention
namespace detail {

struct ObjectTag {
    BulletPhysicsWorld* world = nullptr;
    int32_t body_id = -1;
};

static bool bullet_contact_added_trampoline(
    btManifoldPoint& cp,
    const btCollisionObjectWrapper* colObj0Wrap,
    int /*partId0*/,
    int /*index0*/,
    const btCollisionObjectWrapper* colObj1Wrap,
    int /*partId1*/,
    int /*index1*/)
{
    if (!colObj0Wrap || !colObj1Wrap) {
        return false;
    }
    const btCollisionObject* obj0 = colObj0Wrap->getCollisionObject();
    const btCollisionObject* obj1 = colObj1Wrap->getCollisionObject();
    if (!obj0 || !obj1) {
        return false;
    }
    BulletPhysicsWorld* world = nullptr;
    if (auto* t0 = static_cast<ObjectTag*>(obj0->getUserPointer())) {
        world = t0->world;
    } else if (auto* t1 = static_cast<ObjectTag*>(obj1->getUserPointer())) {
        world = t1->world;
    }
    if (!world) {
        return false;
    }
    return world->handle_contact_added(&cp, obj0, obj1);
}

static void bullet_internal_tick_trampoline(btDynamicsWorld* world, btScalar timeStep)
{
    if (!world) {
        return;
    }
    auto* self = static_cast<BulletPhysicsWorld*>(world->getWorldUserInfo());
    if (self) {
        self->handle_internal_tick(static_cast<float>(timeStep));
    }
}

static void bullet_near_callback_trampoline(
    btBroadphasePair& collisionPair,
    btCollisionDispatcher& dispatcher,
    const btDispatcherInfo& dispatchInfo)
{
    const auto* obj0 = collisionPair.m_pProxy0
        ? static_cast<const btCollisionObject*>(collisionPair.m_pProxy0->m_clientObject)
        : nullptr;
    const auto* obj1 = collisionPair.m_pProxy1
        ? static_cast<const btCollisionObject*>(collisionPair.m_pProxy1->m_clientObject)
        : nullptr;

    BulletPhysicsWorld* world = nullptr;
    if (obj0) {
        if (auto* t0 = static_cast<ObjectTag*>(obj0->getUserPointer())) {
            world = t0->world;
        }
    }
    if (!world && obj1) {
        if (auto* t1 = static_cast<ObjectTag*>(obj1->getUserPointer())) {
            world = t1->world;
        }
    }
    if (world) {
        world->handle_near_callback(&collisionPair, &dispatcher, &dispatchInfo);
    } else {
        btCollisionDispatcher::defaultNearCallback(collisionPair, dispatcher, dispatchInfo);
    }
}

} // namespace detail

BulletPhysicsWorld::BulletPhysicsWorld()
{
    (void)global_contact_added_callback;
}

BulletPhysicsWorld::~BulletPhysicsWorld()
{
    shutdown();
}

void BulletPhysicsWorld::configure_world()
{
    if (!m_world || !m_dispatcher || !m_broadphase) {
        return;
    }
    if (m_soft_info) {
        m_soft_info->m_dispatcher = m_dispatcher.get();
        m_soft_info->m_broadphase = m_broadphase.get();
    }

    m_world->setGravity(btVector3(0, -m_gravity, 0));

    btContactSolverInfo& solver_info = m_world->getSolverInfo();
    solver_info.m_numIterations = m_solver_iterations;
    solver_info.m_splitImpulse = 1;
    solver_info.m_splitImpulsePenetrationThreshold = btScalar(-0.02);
    solver_info.m_erp2 = btScalar(0.2);
    solver_info.m_globalCfm = btScalar(1e-5);
    solver_info.m_solverMode |= SOLVER_USE_WARMSTARTING | SOLVER_USE_2_FRICTION_DIRECTIONS | SOLVER_ENABLE_FRICTION_DIRECTION_CACHING;

    if (!m_filter_callback) {
        m_filter_callback = std::make_unique<MaterialOverlapFilterCallback>(this);
    }
    m_world->getPairCache()->setOverlapFilterCallback(m_filter_callback.get());
    m_dispatcher->setNearCallback(&detail::bullet_near_callback_trampoline);

    gContactAddedCallback = &detail::bullet_contact_added_trampoline;
    m_world->setInternalTickCallback(&detail::bullet_internal_tick_trampoline, this, false);
}

void BulletPhysicsWorld::initialize(float gravity, int solver_iterations)
{
    if (m_world) {
        shutdown();
    }

    const int num_threads = acquire_bullet_task_scheduler();
    m_scheduler_acquired = true;

    m_gravity = gravity;
    m_solver_iterations = std::max(1, solver_iterations);
    m_steps_num = 0;
    m_frozen = false;

    m_soft_info = std::make_unique<btSoftBodyWorldInfo>();
    m_soft_info->air_density = btScalar(1.2);
    m_soft_info->water_density = btScalar(0.0);
    m_soft_info->water_offset = btScalar(0.0);
    m_soft_info->water_normal = btVector3(0, 0, 0);
    m_soft_info->m_gravity.setValue(0, -m_gravity, 0);

    m_collision_config = std::make_unique<btSoftBodyRigidBodyCollisionConfiguration>();
    m_broadphase = std::make_unique<btDbvtBroadphase>();

    if (btGetTaskScheduler() != nullptr && num_threads > 1) {
        m_dispatcher = std::make_unique<btCollisionDispatcherMt>(m_collision_config.get(), 40);
        m_solver_pool = std::make_unique<btConstraintSolverPoolMt>(num_threads);
        m_solver = std::make_unique<btSequentialImpulseConstraintSolverMt>();
        m_world = std::make_unique<btDiscreteDynamicsWorldMt>(
            m_dispatcher.get(),
            m_broadphase.get(),
            m_solver_pool.get(),
            m_solver.get(),
            m_collision_config.get());
        m_soft_world = nullptr;
        m_mt_active = true;
    } else {
        m_dispatcher = std::make_unique<btCollisionDispatcher>(m_collision_config.get());
        m_solver = std::make_unique<btSequentialImpulseConstraintSolver>();
        auto sw = std::make_unique<btSoftRigidDynamicsWorld>(
            m_dispatcher.get(),
            m_broadphase.get(),
            m_solver.get(),
            m_collision_config.get());
        m_soft_world = sw.get();
        m_world = std::move(sw);
        m_mt_active = false;
    }

    m_soft_info->m_sparsesdf.Initialize();
    m_soft_info->m_sparsesdf.Reset();

    configure_world();
}

void BulletPhysicsWorld::ensure_soft_world()
{
    if (m_soft_world != nullptr || !m_world) {
        return;
    }

    m_world->setInternalTickCallback(nullptr, nullptr, false);
    if (m_world->getPairCache()) {
        m_world->getPairCache()->setOverlapFilterCallback(nullptr);
    }

    for (auto& c : m_constraints) {
        if (c) {
            m_world->removeConstraint(c.get());
        }
    }
    for (auto& rec : m_bodies) {
        if (rec && rec->body) {
            m_world->removeRigidBody(rec->body.get());
        }
    }

    m_world.reset();
    m_solver.reset();
    m_solver_pool.reset();
    m_broadphase.reset();
    m_dispatcher.reset();

    m_dispatcher = std::make_unique<btCollisionDispatcher>(m_collision_config.get());
    m_broadphase = std::make_unique<btDbvtBroadphase>();
    m_solver = std::make_unique<btSequentialImpulseConstraintSolver>();
    auto sw = std::make_unique<btSoftRigidDynamicsWorld>(
        m_dispatcher.get(),
        m_broadphase.get(),
        m_solver.get(),
        m_collision_config.get());
    m_soft_world = sw.get();
    m_world = std::move(sw);
    m_mt_active = false;

    configure_world();

    for (auto& rec : m_bodies) {
        if (rec && rec->body) {
            m_world->addRigidBody(rec->body.get());
            if (!rec->gravity_enabled) {
                rec->body->setGravity(btVector3(0, 0, 0));
            }
        }
    }
    for (auto& c : m_constraints) {
        if (c) {
            m_world->addConstraint(c.get(), true);
        }
    }
}

void BulletPhysicsWorld::shutdown()
{
    if (m_world) {
        m_world->setInternalTickCallback(nullptr, nullptr, false);
        if (m_world->getPairCache()) {
            m_world->getPairCache()->setOverlapFilterCallback(nullptr);
        }

        for (auto& c : m_constraints) {
            if (c) {
                m_world->removeConstraint(c.get());
            }
        }
        m_constraints.clear();

        for (btSoftBody* sb : m_soft_bodies) {
            if (sb) {
                if (m_soft_world) {
                    m_soft_world->removeSoftBody(sb);
                }
                delete sb;
            }
        }
        m_soft_bodies.clear();

        for (auto& rec : m_bodies) {
            if (rec && rec->body) {
                m_world->removeRigidBody(rec->body.get());
                delete static_cast<detail::ObjectTag*>(rec->body->getUserPointer());
                rec->body->setUserPointer(nullptr);
                delete rec->body->getMotionState();
            }
        }
        m_bodies.clear();
    }

    m_world.reset();
    m_soft_world = nullptr;
    m_filter_callback.reset();
    m_solver.reset();
    m_solver_pool.reset();
    m_broadphase.reset();
    m_dispatcher.reset();
    m_collision_config.reset();
    m_soft_info.reset();
    m_mt_active = false;

    if (m_scheduler_acquired) {
        release_bullet_task_scheduler();
        m_scheduler_acquired = false;
    }
}

void BulletPhysicsWorld::set_gravity(float g)
{
    m_gravity = g;
    if (m_world) {
        m_world->setGravity(btVector3(0, -m_gravity, 0));
    }
    if (m_soft_info) {
        m_soft_info->m_gravity.setValue(0, -m_gravity, 0);
    }
    for (auto& rec : m_bodies) {
        if (rec && rec->body && rec->body->getInvMass() > 0.0f && rec->gravity_enabled) {
            rec->body->setGravity(btVector3(0, -m_gravity, 0));
        }
    }
}

void BulletPhysicsWorld::set_fixed_step(float step) noexcept
{
    if (step > 1e-4f && std::isfinite(step)) {
        m_fixed_step = step;
    }
}

void BulletPhysicsWorld::set_solver_iterations(int iterations)
{
    m_solver_iterations = std::max(1, iterations);
    if (m_world) {
        m_world->getSolverInfo().m_numIterations = m_solver_iterations;
    }
}

void BulletPhysicsWorld::set_velocity_limits(float max_linear, float max_angular) noexcept
{
    if (max_linear > 0.0f) {
        m_max_linear_speed = max_linear;
    }
    if (max_angular > 0.0f) {
        m_max_angular_speed = max_angular;
    }
}

void BulletPhysicsWorld::step(float dt, int max_substeps)
{
    if (!m_world || m_frozen || !(dt > 0.0f) || !std::isfinite(dt)) {
        return;
    }
    m_world->stepSimulation(btScalar(dt), std::max(1, max_substeps), btScalar(m_fixed_step));
    if (m_soft_world != nullptr && !m_soft_bodies.empty() && m_soft_info) {
        m_soft_info->m_sparsesdf.GarbageCollect();
    }
}

void BulletPhysicsWorld::step_once()
{
    if (!m_world || m_frozen) {
        return;
    }
    // maxSubSteps=0 forces Bullet to execute a single exact step of size m_fixed_step
    m_world->stepSimulation(btScalar(m_fixed_step), 0, btScalar(m_fixed_step));
    if (m_soft_world != nullptr && !m_soft_bodies.empty() && m_soft_info) {
        m_soft_info->m_sparsesdf.GarbageCollect();
    }
}

BulletPhysicsWorld::BodyRecord* BulletPhysicsWorld::find_body(int32_t body_id)
{
    if (body_id < 0 || static_cast<size_t>(body_id) >= m_bodies.size()) {
        return nullptr;
    }
    return m_bodies[static_cast<size_t>(body_id)].get();
}

const BulletPhysicsWorld::BodyRecord* BulletPhysicsWorld::find_body(int32_t body_id) const
{
    if (body_id < 0 || static_cast<size_t>(body_id) >= m_bodies.size()) {
        return nullptr;
    }
    return m_bodies[static_cast<size_t>(body_id)].get();
}

int32_t BulletPhysicsWorld::create_rigid_body(const RigidBodyDesc& desc)
{
    if (!m_world) {
        return -1;
    }

    auto rec = std::make_unique<BodyRecord>();
    rec->id = static_cast<int32_t>(m_bodies.size());
    rec->owner = this;
    rec->material_idx = desc.material_idx;
    rec->collision_enabled = true;
    rec->gravity_enabled = true;

    switch (desc.shape) {
    case ShapeKind::Box:
        rec->shape = std::make_unique<btBoxShape>(to_bt(desc.half_extents));
        break;
    case ShapeKind::Sphere:
        rec->shape = std::make_unique<btSphereShape>(btScalar(std::max(1e-3f, desc.half_extents.x)));
        break;
    case ShapeKind::CapsuleY: {
        const float r = std::max(1e-3f, desc.half_extents.x);
        const float cyl_h = std::max(1e-3f, desc.half_extents.y - 2.0f * r);
        rec->shape = std::make_unique<btCapsuleShape>(btScalar(r), btScalar(cyl_h));
        break;
    }
    case ShapeKind::CylinderY:
        rec->shape = std::make_unique<btCylinderShape>(to_bt(desc.half_extents));
        break;
    case ShapeKind::StaticPlane:
        rec->shape = std::make_unique<btStaticPlaneShape>(to_bt(desc.half_extents).normalized(), btScalar(desc.plane_constant));
        break;
    case ShapeKind::StaticTriangleMesh: {
        rec->mesh_vertex_storage.reserve(desc.mesh_vertices.size() * 3);
        for (const Vec3& v : desc.mesh_vertices) {
            rec->mesh_vertex_storage.push_back(v.x);
            rec->mesh_vertex_storage.push_back(v.y);
            rec->mesh_vertex_storage.push_back(v.z);
        }
        rec->mesh_index_storage.reserve(desc.mesh_indices.size());
        for (uint32_t idx : desc.mesh_indices) {
            rec->mesh_index_storage.push_back(static_cast<int>(idx));
        }
        btIndexedMesh mesh{};
        mesh.m_numTriangles = static_cast<int>(rec->mesh_index_storage.size() / 3);
        mesh.m_triangleIndexBase = reinterpret_cast<const unsigned char*>(rec->mesh_index_storage.data());
        mesh.m_triangleIndexStride = 3 * static_cast<int>(sizeof(int));
        mesh.m_numVertices = static_cast<int>(desc.mesh_vertices.size());
        mesh.m_vertexBase = reinterpret_cast<const unsigned char*>(rec->mesh_vertex_storage.data());
        mesh.m_vertexStride = 3 * static_cast<int>(sizeof(float));
        mesh.m_indexType = PHY_INTEGER;
        mesh.m_vertexType = PHY_FLOAT;
        rec->mesh_interface = std::make_unique<btTriangleIndexVertexArray>();
        rec->mesh_interface->addIndexedMesh(mesh, PHY_INTEGER);
        rec->shape = std::make_unique<btBvhTriangleMeshShape>(rec->mesh_interface.get(), true, true);
        break;
    }
    }

    const bool is_dynamic = (desc.mass > 0.0f) &&
                            (desc.shape != ShapeKind::StaticPlane) &&
                            (desc.shape != ShapeKind::StaticTriangleMesh);
    const btScalar mass = is_dynamic ? btScalar(desc.mass) : btScalar(0.0);
    btVector3 local_inertia(0, 0, 0);
    if (is_dynamic) {
        rec->shape->calculateLocalInertia(mass, local_inertia);
    }

    btTransform start_xf;
    start_xf.setIdentity();
    start_xf.setOrigin(to_bt(desc.position));
    start_xf.setRotation(to_bt(desc.rotation));

    auto* motion_state = new btDefaultMotionState(start_xf);
    btRigidBody::btRigidBodyConstructionInfo rb_info(mass, motion_state, rec->shape.get(), local_inertia);
    rb_info.m_linearDamping = btScalar(desc.linear_damping);
    rb_info.m_angularDamping = btScalar(desc.angular_damping);

    const GameMaterial& mtl = m_materials.get_by_index(desc.material_idx);
    rb_info.m_friction = btScalar(std::max(0.0f, mtl.ph_friction));
    rb_info.m_restitution = btScalar(mtl.has_flag(flBounceable) ? std::clamp(mtl.ph_bouncing, 0.0f, 0.99f) : 0.0f);

    rec->body = std::make_unique<btRigidBody>(rb_info);
    rec->body->setCollisionFlags(rec->body->getCollisionFlags() | btCollisionObject::CF_CUSTOM_MATERIAL_CALLBACK);
    rec->body->setUserIndex(static_cast<int>(desc.material_idx));
    rec->body->setUserPointer(new detail::ObjectTag{this, rec->id});

    if (desc.lock_rotation) {
        rec->body->setAngularFactor(btVector3(0, 0, 0));
    }
    if (desc.disable_deactivation) {
        rec->body->setActivationState(DISABLE_DEACTIVATION);
    }

    m_world->addRigidBody(rec->body.get());

    const int32_t id = rec->id;
    m_bodies.push_back(std::move(rec));
    return id;
}

void BulletPhysicsWorld::destroy_rigid_body(int32_t body_id)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    if (m_world) {
        m_world->removeRigidBody(rec->body.get());
    }
    delete static_cast<detail::ObjectTag*>(rec->body->getUserPointer());
    rec->body->setUserPointer(nullptr);
    delete rec->body->getMotionState();
    rec->body.reset();
    rec->shape.reset();
    rec->mesh_interface.reset();
    rec->contact_callback = nullptr;
}

BodyState BulletPhysicsWorld::get_body_state(int32_t body_id) const
{
    BodyState st{};
    const BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        st.valid = false;
        return st;
    }
    const btTransform& xf = rec->body->getWorldTransform();
    const btVector3& lv = rec->body->getLinearVelocity();
    const btVector3& av = rec->body->getAngularVelocity();
    st.position = from_bt(xf.getOrigin());
    st.rotation = from_bt(xf.getRotation());
    st.linear_velocity = from_bt(lv);
    st.angular_velocity = from_bt(av);
    st.active = rec->body->isActive();
    st.valid = is_finite_vec(xf.getOrigin()) && is_finite_quat(xf.getRotation()) &&
               is_finite_vec(lv) && is_finite_vec(av);
    return st;
}

void BulletPhysicsWorld::set_body_transform(int32_t body_id, const Vec3& pos, const Quat& rot)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    btTransform xf;
    xf.setOrigin(to_bt(pos));
    xf.setRotation(to_bt(rot));
    rec->body->setWorldTransform(xf);
    if (rec->body->getMotionState()) {
        rec->body->getMotionState()->setWorldTransform(xf);
    }
    rec->body->activate(true);
}

void BulletPhysicsWorld::set_body_linear_velocity(int32_t body_id, const Vec3& vel)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->body->setLinearVelocity(to_bt(vel));
    rec->body->activate(true);
}

void BulletPhysicsWorld::set_body_angular_velocity(int32_t body_id, const Vec3& vel)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->body->setAngularVelocity(to_bt(vel));
    rec->body->activate(true);
}

void BulletPhysicsWorld::apply_central_impulse(int32_t body_id, const Vec3& impulse)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->body->applyCentralImpulse(to_bt(impulse));
    rec->body->activate(true);
}

void BulletPhysicsWorld::apply_central_force(int32_t body_id, const Vec3& force)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->body->applyCentralForce(to_bt(force));
    rec->body->activate(true);
}

void BulletPhysicsWorld::set_body_material(int32_t body_id, uint16_t material_idx)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->material_idx = material_idx;
    rec->body->setUserIndex(static_cast<int>(material_idx));
    const GameMaterial& mtl = m_materials.get_by_index(material_idx);
    rec->body->setFriction(btScalar(std::max(0.0f, mtl.ph_friction)));
    rec->body->setRestitution(btScalar(mtl.has_flag(flBounceable) ? std::clamp(mtl.ph_bouncing, 0.0f, 0.99f) : 0.0f));
}

void BulletPhysicsWorld::set_body_contact_callback(int32_t body_id, ContactCallback cb)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec) {
        return;
    }
    rec->contact_callback = std::move(cb);
}

void BulletPhysicsWorld::set_body_collision_enabled(int32_t body_id, bool enabled)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->collision_enabled = enabled;
    int flags = rec->body->getCollisionFlags();
    if (enabled) {
        flags &= ~btCollisionObject::CF_NO_CONTACT_RESPONSE;
    } else {
        flags |= btCollisionObject::CF_NO_CONTACT_RESPONSE;
    }
    rec->body->setCollisionFlags(flags);
}

void BulletPhysicsWorld::set_body_gravity_enabled(int32_t body_id, bool enabled)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body) {
        return;
    }
    rec->gravity_enabled = enabled;
    if (enabled) {
        rec->body->setGravity(btVector3(0, -m_gravity, 0));
    } else {
        rec->body->setGravity(btVector3(0, 0, 0));
    }
    rec->body->activate(true);
}

void BulletPhysicsWorld::resize_capsule_body(int32_t body_id, float radius, float total_height)
{
    BodyRecord* rec = find_body(body_id);
    if (!rec || !rec->body || !m_world) {
        return;
    }
    const float r = std::max(1e-3f, radius);
    const float cyl_h = std::max(1e-3f, total_height - 2.0f * r);
    auto new_shape = std::make_unique<btCapsuleShape>(btScalar(r), btScalar(cyl_h));

    m_world->removeRigidBody(rec->body.get());
    rec->shape = std::move(new_shape);
    rec->body->setCollisionShape(rec->shape.get());
    m_world->addRigidBody(rec->body.get());
    if (!rec->gravity_enabled) {
        rec->body->setGravity(btVector3(0, 0, 0));
    }
    rec->body->activate(true);
}

int32_t BulletPhysicsWorld::create_ball_joint(int32_t body_a, int32_t body_b, const Vec3& pivot_world)
{
    BodyRecord* ra = find_body(body_a);
    BodyRecord* rb = find_body(body_b);
    if (!m_world || !ra || !ra->body) {
        return -1;
    }
    const btVector3 p_world = to_bt(pivot_world);
    const btVector3 pivot_a = ra->body->getWorldTransform().inverse() * p_world;

    std::unique_ptr<btPoint2PointConstraint> c;
    if (rb && rb->body) {
        const btVector3 pivot_b = rb->body->getWorldTransform().inverse() * p_world;
        c = std::make_unique<btPoint2PointConstraint>(*ra->body, *rb->body, pivot_a, pivot_b);
    } else {
        c = std::make_unique<btPoint2PointConstraint>(*ra->body, pivot_a);
    }
    m_world->addConstraint(c.get(), true);
    const int32_t id = static_cast<int32_t>(m_constraints.size());
    m_constraints.push_back(std::move(c));
    return id;
}

int32_t BulletPhysicsWorld::create_hinge_joint(
    int32_t body_a,
    int32_t body_b,
    const Vec3& pivot_world,
    const Vec3& axis_world,
    float low_limit,
    float high_limit)
{
    BodyRecord* ra = find_body(body_a);
    BodyRecord* rb = find_body(body_b);
    if (!m_world || !ra || !ra->body) {
        return -1;
    }
    const btVector3 p_world = to_bt(pivot_world);
    const btVector3 ax_w = to_bt(axis_world).normalized();
    const btTransform inv_a = ra->body->getWorldTransform().inverse();
    const btVector3 pivot_a = inv_a * p_world;
    const btVector3 axis_a = inv_a.getBasis() * ax_w;

    std::unique_ptr<btHingeConstraint> c;
    if (rb && rb->body) {
        const btTransform inv_b = rb->body->getWorldTransform().inverse();
        const btVector3 pivot_b = inv_b * p_world;
        const btVector3 axis_b = inv_b.getBasis() * ax_w;
        c = std::make_unique<btHingeConstraint>(*ra->body, *rb->body, pivot_a, pivot_b, axis_a, axis_b);
    } else {
        c = std::make_unique<btHingeConstraint>(*ra->body, pivot_a, axis_a);
    }
    if (low_limit <= high_limit) {
        c->setLimit(btScalar(low_limit), btScalar(high_limit));
    }
    m_world->addConstraint(c.get(), true);
    const int32_t id = static_cast<int32_t>(m_constraints.size());
    m_constraints.push_back(std::move(c));
    return id;
}

int32_t BulletPhysicsWorld::create_ragdoll_joint(
    int32_t body_a,
    int32_t body_b,
    const Vec3& pivot_world,
    const Vec3& angular_lower_limit,
    const Vec3& angular_upper_limit,
    float damping)
{
    BodyRecord* ra = find_body(body_a);
    BodyRecord* rb = find_body(body_b);
    if (!m_world || !ra || !ra->body || !rb || !rb->body) {
        return -1;
    }
    btTransform frame_world;
    frame_world.setIdentity();
    frame_world.setOrigin(to_bt(pivot_world));

    const btTransform frame_a = ra->body->getWorldTransform().inverse() * frame_world;
    const btTransform frame_b = rb->body->getWorldTransform().inverse() * frame_world;

    auto c = std::make_unique<btGeneric6DofSpring2Constraint>(*ra->body, *rb->body, frame_a, frame_b);
    c->setLinearLowerLimit(btVector3(0, 0, 0));
    c->setLinearUpperLimit(btVector3(0, 0, 0));
    c->setAngularLowerLimit(to_bt(angular_lower_limit));
    c->setAngularUpperLimit(to_bt(angular_upper_limit));
    for (int axis = 3; axis < 6; ++axis) {
        c->setDamping(axis, btScalar(damping));
        c->setParam(BT_CONSTRAINT_STOP_ERP, btScalar(0.2), axis);
        c->setParam(BT_CONSTRAINT_STOP_CFM, btScalar(1e-4), axis);
    }
    m_world->addConstraint(c.get(), true);
    const int32_t id = static_cast<int32_t>(m_constraints.size());
    m_constraints.push_back(std::move(c));
    return id;
}

int32_t BulletPhysicsWorld::create_hinge2_wheel_joint(
    int32_t chassis_body,
    int32_t wheel_body,
    const Vec3& anchor_world,
    const Vec3& steer_axis,
    const Vec3& wheel_axis,
    float suspension_stiffness,
    float suspension_damping,
    float suspension_lower,
    float suspension_upper)
{
    BodyRecord* ra = find_body(chassis_body);
    BodyRecord* rb = find_body(wheel_body);
    if (!m_world || !ra || !ra->body || !rb || !rb->body) {
        return -1;
    }
    btVector3 anchor = to_bt(anchor_world);
    btVector3 axis1 = to_bt(steer_axis).normalized();
    btVector3 axis2 = to_bt(wheel_axis).normalized();

    auto c = std::make_unique<btHinge2Constraint>(*ra->body, *rb->body, anchor, axis1, axis2);
    c->setLowerLimit(btScalar(0.0));
    c->setUpperLimit(btScalar(0.0));
    c->setLinearLowerLimit(btVector3(0, 0, btScalar(suspension_lower)));
    c->setLinearUpperLimit(btVector3(0, 0, btScalar(suspension_upper)));
    c->enableSpring(2, true);
    c->setStiffness(2, btScalar(suspension_stiffness));
    c->setDamping(2, btScalar(suspension_damping));
    c->setEquilibriumPoint(2, btScalar(0.0));
    // Wheel spin axis (index 3 in btHinge2Constraint) is free
    c->setAngularLowerLimit(btVector3(1, 0, 0));
    c->setAngularUpperLimit(btVector3(-1, 0, 0));

    m_world->addConstraint(c.get(), true);
    const int32_t id = static_cast<int32_t>(m_constraints.size());
    m_constraints.push_back(std::move(c));
    return id;
}

void BulletPhysicsWorld::set_hinge2_drive(int32_t joint_id, float target_angular_vel, float max_motor_force)
{
    if (joint_id < 0 || static_cast<size_t>(joint_id) >= m_constraints.size()) {
        return;
    }
    auto* h2 = dynamic_cast<btHinge2Constraint*>(m_constraints[static_cast<size_t>(joint_id)].get());
    if (!h2) {
        return;
    }
    h2->enableMotor(3, max_motor_force > 0.0f);
    h2->setTargetVelocity(3, btScalar(target_angular_vel));
    h2->setMaxMotorForce(3, btScalar(max_motor_force));
    h2->getRigidBodyA().activate(true);
    h2->getRigidBodyB().activate(true);
}

void BulletPhysicsWorld::set_hinge2_steer(int32_t joint_id, float target_angle_rad, float max_motor_force)
{
    if (joint_id < 0 || static_cast<size_t>(joint_id) >= m_constraints.size()) {
        return;
    }
    auto* h2 = dynamic_cast<btHinge2Constraint*>(m_constraints[static_cast<size_t>(joint_id)].get());
    if (!h2) {
        return;
    }
    const float clamped = std::clamp(target_angle_rad, -0.7f, 0.7f);
    h2->setLowerLimit(btScalar(clamped));
    h2->setUpperLimit(btScalar(clamped));
    h2->enableMotor(5, true);
    h2->setServo(5, true);
    h2->setServoTarget(5, btScalar(clamped));
    h2->setMaxMotorForce(5, btScalar(max_motor_force));
    h2->getRigidBodyA().activate(true);
    h2->getRigidBodyB().activate(true);
}

void BulletPhysicsWorld::set_hinge_motor(int32_t joint_id, float target_velocity, float max_impulse)
{
    if (joint_id < 0 || static_cast<size_t>(joint_id) >= m_constraints.size()) {
        return;
    }
    auto* h = dynamic_cast<btHingeConstraint*>(m_constraints[static_cast<size_t>(joint_id)].get());
    if (!h) {
        return;
    }
    h->enableAngularMotor(max_impulse > 0.0f, btScalar(target_velocity), btScalar(max_impulse));
}

int32_t BulletPhysicsWorld::create_soft_rope(const Vec3& from, const Vec3& to, int segments, int fixeds)
{
    if (!m_world || !m_soft_info) {
        return -1;
    }
    ensure_soft_world();
    if (!m_soft_world) {
        return -1;
    }
    btSoftBody* rope = btSoftBodyHelpers::CreateRope(
        *m_soft_info,
        to_bt(from),
        to_bt(to),
        std::max(1, segments),
        fixeds);
    rope->m_cfg.piterations = 4;
    rope->setTotalMass(btScalar(5.0));
    m_soft_world->addSoftBody(rope);
    const int32_t id = static_cast<int32_t>(m_soft_bodies.size());
    m_soft_bodies.push_back(rope);
    return id;
}

Vec3 BulletPhysicsWorld::get_soft_rope_node_position(int32_t soft_id, int node_idx) const
{
    if (soft_id < 0 || static_cast<size_t>(soft_id) >= m_soft_bodies.size()) {
        return {};
    }
    const btSoftBody* sb = m_soft_bodies[static_cast<size_t>(soft_id)];
    if (!sb || node_idx < 0 || node_idx >= sb->m_nodes.size()) {
        return {};
    }
    return from_bt(sb->m_nodes[node_idx].m_x);
}

RayHit BulletPhysicsWorld::ray_test(const Vec3& from, const Vec3& to, int32_t ignore_body_id) const
{
    RayHit out{};
    if (!m_world) {
        return out;
    }
    struct FilteredRayCallback final : btCollisionWorld::ClosestRayResultCallback {
        int32_t ignore_id = -1;
        FilteredRayCallback(const btVector3& f, const btVector3& t, int32_t ig)
            : ClosestRayResultCallback(f, t), ignore_id(ig)
        {}
        bool needsCollision(btBroadphaseProxy* proxy0) const override
        {
            if (!ClosestRayResultCallback::needsCollision(proxy0)) {
                return false;
            }
            const auto* obj = static_cast<const btCollisionObject*>(proxy0->m_clientObject);
            if (obj && ignore_id >= 0) {
                if (const auto* tag = static_cast<const detail::ObjectTag*>(obj->getUserPointer())) {
                    if (tag->body_id == ignore_id) {
                        return false;
                    }
                }
            }
            return true;
        }
    };

    const btVector3 f = to_bt(from);
    const btVector3 t = to_bt(to);
    FilteredRayCallback cb(f, t, ignore_body_id);
    m_world->rayTest(f, t, cb);
    if (cb.hasHit() && cb.m_collisionObject) {
        out.hit = true;
        out.point = from_bt(cb.m_hitPointWorld);
        out.normal = from_bt(cb.m_hitNormalWorld);
        out.distance = static_cast<float>((t - f).length() * cb.m_closestHitFraction);
        out.material_idx = static_cast<uint16_t>(std::max(0, cb.m_collisionObject->getUserIndex()));
        if (const auto* tag = static_cast<const detail::ObjectTag*>(cb.m_collisionObject->getUserPointer())) {
            out.body_id = tag->body_id;
        }
    }
    return out;
}

bool BulletPhysicsWorld::handle_broadphase_filter(const void* proxy0_obj, const void* proxy1_obj) const
{
    const auto* obj0 = static_cast<const btCollisionObject*>(proxy0_obj);
    const auto* obj1 = static_cast<const btCollisionObject*>(proxy1_obj);
    if (!obj0 || !obj1) {
        return true;
    }

    const auto* tag0 = static_cast<const detail::ObjectTag*>(obj0->getUserPointer());
    const auto* tag1 = static_cast<const detail::ObjectTag*>(obj1->getUserPointer());
    const BodyRecord* rec0 = tag0 ? find_body(tag0->body_id) : nullptr;
    const BodyRecord* rec1 = tag1 ? find_body(tag1->body_id) : nullptr;

    if ((rec0 && !rec0->collision_enabled) || (rec1 && !rec1->collision_enabled)) {
        return false;
    }

    const uint16_t mat0 = static_cast<uint16_t>(std::max(0, obj0->getUserIndex()));
    const uint16_t mat1 = static_cast<uint16_t>(std::max(0, obj1->getUserIndex()));
    const GameMaterial& m0 = m_materials.get_by_index(mat0);
    const GameMaterial& m1 = m_materials.get_by_index(mat1);

    // Pure passable surfaces without custom callbacks or slowdown skip broadphase pairs completely.
    const bool passable = m0.has_flag(flPassable) || m1.has_flag(flPassable);
    const bool has_slowdown = m0.has_flag(flSlowDown) || m1.has_flag(flSlowDown) ||
                              m0.has_flag(flLiquid) || m1.has_flag(flLiquid);
    const bool has_custom_cb = (rec0 && rec0->contact_callback) || (rec1 && rec1->contact_callback);
    if (passable && !has_slowdown && !has_custom_cb) {
        return false;
    }
    return true;
}

bool BulletPhysicsWorld::handle_contact_added(
    void* manifold_point,
    const void* col_obj0,
    const void* col_obj1)
{
    auto* cp = static_cast<btManifoldPoint*>(manifold_point);
    const auto* obj0 = static_cast<const btCollisionObject*>(col_obj0);
    const auto* obj1 = static_cast<const btCollisionObject*>(col_obj1);
    if (!cp || !obj0 || !obj1) {
        return false;
    }

    const auto* tag0 = static_cast<const detail::ObjectTag*>(obj0->getUserPointer());
    const auto* tag1 = static_cast<const detail::ObjectTag*>(obj1->getUserPointer());
    const BodyRecord* rec0 = tag0 ? find_body(tag0->body_id) : nullptr;
    const BodyRecord* rec1 = tag1 ? find_body(tag1->body_id) : nullptr;

    const uint16_t mat0 = static_cast<uint16_t>(std::max(0, obj0->getUserIndex()));
    const uint16_t mat1 = static_cast<uint16_t>(std::max(0, obj1->getUserIndex()));

    btVector3 v0(0, 0, 0);
    btVector3 v1(0, 0, 0);
    if (const auto* rb0 = btRigidBody::upcast(obj0)) {
        v0 = rb0->getLinearVelocity();
    }
    if (const auto* rb1 = btRigidBody::upcast(obj1)) {
        v1 = rb1->getLinearVelocity();
    }
    const btVector3 rel_v = v0 - v1;
    const float approach_speed = static_cast<float>(std::max(btScalar(0.0), -rel_v.dot(cp->m_normalWorldOnB)));

    ResolvedContactSurface surf = m_materials.resolve_contact(mat0, mat1, m_fixed_step, approach_speed);

    ContactEvent ev{};
    ev.material_idx_a = mat0;
    ev.material_idx_b = mat1;
    ev.body_id_a = tag0 ? tag0->body_id : -1;
    ev.body_id_b = tag1 ? tag1->body_id : -1;
    ev.point = from_bt(cp->getPositionWorldOnB());
    ev.normal_on_b = from_bt(cp->m_normalWorldOnB);
    ev.penetration_depth = static_cast<float>(std::max(btScalar(0.0), -cp->getDistance()));
    ev.approach_speed = approach_speed;

    if ((rec0 && rec0->contact_callback) || (rec1 && rec1->contact_callback)) {
        std::lock_guard<std::mutex> lk(m_contact_cb_mutex);
        if (rec0 && rec0->contact_callback) {
            rec0->contact_callback(ev, surf);
        }
        if (rec1 && rec1->contact_callback) {
            rec1->contact_callback(ev, surf);
        }
    }

    if (!surf.do_collide) {
        // Tag contact point for immediate removal by handle_near_callback so the solver sees zero impulse
        cp->m_userPersistentData = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
        cp->m_distance1 = btScalar(1e6);
        cp->m_combinedFriction = btScalar(0.0);
        cp->m_combinedRestitution = btScalar(0.0);
        return true;
    }

    cp->m_userPersistentData = nullptr;
    cp->m_combinedFriction = btScalar(surf.friction);
    cp->m_combinedRestitution = btScalar(surf.restitution);
    cp->m_contactERP = btScalar(surf.erp);
    cp->m_contactCFM = btScalar(surf.cfm);
    return true;
}

void BulletPhysicsWorld::handle_near_callback(
    void* collision_pair_ptr,
    void* dispatcher_ptr,
    const void* dispatch_info_ptr)
{
    auto& pair = *static_cast<btBroadphasePair*>(collision_pair_ptr);
    auto& dispatcher = *static_cast<btCollisionDispatcher*>(dispatcher_ptr);
    const auto& dispatch_info = *static_cast<const btDispatcherInfo*>(dispatch_info_ptr);

    btCollisionDispatcher::defaultNearCallback(pair, dispatcher, dispatch_info);

    if (!pair.m_algorithm) {
        return;
    }

    btManifoldArray manifolds;
    pair.m_algorithm->getAllContactManifolds(manifolds);
    for (int m = 0; m < manifolds.size(); ++m) {
        btPersistentManifold* manifold = manifolds[m];
        if (!manifold) {
            continue;
        }
        const btCollisionObject* obj0 = manifold->getBody0();
        const btCollisionObject* obj1 = manifold->getBody1();
        if (!obj0 || !obj1) {
            continue;
        }
        const uint16_t mat0 = static_cast<uint16_t>(std::max(0, obj0->getUserIndex()));
        const uint16_t mat1 = static_cast<uint16_t>(std::max(0, obj1->getUserIndex()));
        const GameMaterial& m0 = m_materials.get_by_index(mat0);
        const GameMaterial& m1 = m_materials.get_by_index(mat1);
        const bool pair_passable = m0.has_flag(flPassable) || m1.has_flag(flPassable);

        for (int k = manifold->getNumContacts() - 1; k >= 0; --k) {
            btManifoldPoint& pt = manifold->getContactPoint(k);
            if (pair_passable || pt.m_userPersistentData != nullptr) {
                manifold->removeContactPoint(k);
            }
        }
    }
}

void BulletPhysicsWorld::handle_internal_tick(float time_step)
{
    ++m_steps_num;

    // Apply slowdown / liquid drag for active manifolds touching flSlowDown/flLiquid materials
    if (m_dispatcher) {
        const int num_manifolds = m_dispatcher->getNumManifolds();
        for (int i = 0; i < num_manifolds; ++i) {
            btPersistentManifold* manifold = m_dispatcher->getManifoldByIndexInternal(i);
            if (!manifold || manifold->getNumContacts() == 0) {
                continue;
            }
            const btCollisionObject* obj0 = manifold->getBody0();
            const btCollisionObject* obj1 = manifold->getBody1();
            if (!obj0 || !obj1) {
                continue;
            }
            const uint16_t mat0 = static_cast<uint16_t>(std::max(0, obj0->getUserIndex()));
            const uint16_t mat1 = static_cast<uint16_t>(std::max(0, obj1->getUserIndex()));
            const GameMaterial& m0 = m_materials.get_by_index(mat0);
            const GameMaterial& m1 = m_materials.get_by_index(mat1);

            const bool slowdown = m0.has_flag(flSlowDown) || m1.has_flag(flSlowDown) ||
                                  m0.has_flag(flLiquid) || m1.has_flag(flLiquid);
            if (!slowdown) {
                continue;
            }
            const float factor = std::clamp(std::min(m0.flotation_factor, m1.flotation_factor), 0.05f, 0.99f);
            const float drag_scale = std::pow(factor, std::max(0.001f, time_step * 10.0f));

            auto apply_drag = [drag_scale](const btCollisionObject* o) {
                if (auto* rb = const_cast<btRigidBody*>(btRigidBody::upcast(o))) {
                    if (rb->getInvMass() > 0.0f) {
                        rb->setLinearVelocity(rb->getLinearVelocity() * btScalar(drag_scale));
                    }
                }
            };
            apply_drag(obj0);
            apply_drag(obj1);
        }
    }

    sanitize_bodies();
}

void BulletPhysicsWorld::sanitize_bodies()
{
    const btScalar max_lin2 = btScalar(m_max_linear_speed * m_max_linear_speed);
    const btScalar max_ang2 = btScalar(m_max_angular_speed * m_max_angular_speed);

    for (auto& rec : m_bodies) {
        if (!rec || !rec->body || rec->body->getInvMass() <= 0.0f) {
            continue;
        }
        btRigidBody* rb = rec->body.get();
        btVector3 lv = rb->getLinearVelocity();
        if (!is_finite_vec(lv)) {
            rb->setLinearVelocity(btVector3(0, 0, 0));
        } else if (lv.length2() > max_lin2) {
            rb->setLinearVelocity(lv.normalized() * btScalar(m_max_linear_speed));
        }

        btVector3 av = rb->getAngularVelocity();
        if (!is_finite_vec(av)) {
            rb->setAngularVelocity(btVector3(0, 0, 0));
        } else if (av.length2() > max_ang2) {
            rb->setAngularVelocity(av.normalized() * btScalar(m_max_angular_speed));
        }

        btTransform xf = rb->getWorldTransform();
        if (!is_finite_vec(xf.getOrigin()) || !is_finite_quat(xf.getRotation())) {
            xf.setIdentity();
            rb->setWorldTransform(xf);
        }
    }
}

// ============================================================================
// BulletCharacterController (CPHCharacter / CElevatorState parity)
// ============================================================================

BulletCharacterController::BulletCharacterController(BulletPhysicsWorld& world, const CharacterDesc& desc)
    : m_world(world)
    , m_desc(desc)
    , m_current_height(desc.standing_height)
{
    RigidBodyDesc rb{};
    rb.shape = ShapeKind::CapsuleY;
    rb.half_extents = {desc.radius, desc.standing_height, desc.radius};
    rb.mass = desc.mass;
    rb.position = desc.start_position;
    rb.material_idx = desc.material_idx;
    rb.lock_rotation = true;
    rb.disable_deactivation = true;
    m_body_id = m_world.create_rigid_body(rb);
}

BulletCharacterController::~BulletCharacterController()
{
    if (m_body_id >= 0) {
        m_world.destroy_rigid_body(m_body_id);
        m_body_id = -1;
    }
}

Vec3 BulletCharacterController::center_position() const
{
    return m_world.get_body_state(m_body_id).position;
}

Vec3 BulletCharacterController::feet_position() const
{
    Vec3 p = center_position();
    p.y -= m_current_height * 0.5f;
    return p;
}

Vec3 BulletCharacterController::velocity() const
{
    return m_world.get_body_state(m_body_id).linear_velocity;
}

bool BulletCharacterController::has_headroom_for_standing() const
{
    const Vec3 feet = feet_position();
    const Vec3 from{feet.x, feet.y + m_current_height * 0.5f, feet.z};
    const Vec3 to{feet.x, feet.y + m_desc.standing_height + 0.05f, feet.z};
    const RayHit hit = m_world.ray_test(from, to, m_body_id);
    if (!hit.hit) {
        return true;
    }
    const GameMaterial& mtl = m_world.materials().get_by_index(hit.material_idx);
    if (mtl.has_flag(flPassable)) {
        return true;
    }
    return false;
}

bool BulletCharacterController::set_crouch(bool crouch)
{
    if (crouch == m_crouching) {
        return true;
    }
    if (!crouch && !has_headroom_for_standing()) {
        return false;
    }
    const Vec3 feet = feet_position();
    const float new_h = crouch ? m_desc.crouch_height : m_desc.standing_height;
    m_world.resize_capsule_body(m_body_id, m_desc.radius, new_h);
    m_current_height = new_h;
    m_crouching = crouch;
    m_world.set_body_transform(m_body_id, {feet.x, feet.y + new_h * 0.5f, feet.z});
    return true;
}

void BulletCharacterController::set_desired_move(float vx, float vz)
{
    m_desired_vx = vx;
    m_desired_vz = vz;
}

bool BulletCharacterController::detect_ground() const
{
    const Vec3 c = center_position();
    const float half_h = m_current_height * 0.5f;
    const Vec3 to{c.x, c.y - half_h - 0.08f, c.z};
    const RayHit hit = m_world.ray_test(c, to, m_body_id);
    if (!hit.hit) {
        return false;
    }
    const GameMaterial& mtl = m_world.materials().get_by_index(hit.material_idx);
    if (mtl.has_flag(flPassable)) {
        return false;
    }
    return hit.normal.y > 0.5f;
}

bool BulletCharacterController::detect_ladder_surface() const
{
    const Vec3 c = center_position();
    const float probe = m_desc.radius + 0.25f;
    const Vec3 dirs[4] = {
        { 1.0f, 0.0f,  0.0f},
        {-1.0f, 0.0f,  0.0f},
        { 0.0f, 0.0f,  1.0f},
        { 0.0f, 0.0f, -1.0f},
    };
    for (const Vec3& d : dirs) {
        const Vec3 to{c.x + d.x * probe, c.y, c.z + d.z * probe};
        const RayHit hit = m_world.ray_test(c, to, m_body_id);
        if (hit.hit) {
            const GameMaterial& mtl = m_world.materials().get_by_index(hit.material_idx);
            if (mtl.has_flag(flClimable)) {
                return true;
            }
        }
    }
    return false;
}

bool BulletCharacterController::jump(float jump_speed)
{
    pre_step();
    if (m_ladder_state == LadderState::Climbing) {
        depart_ladder();
        Vec3 v = velocity();
        v.y = jump_speed * 0.75f;
        m_world.set_body_linear_velocity(m_body_id, v);
        m_env = CharacterEnvironment::InAir;
        return true;
    }
    if (m_env != CharacterEnvironment::OnGround) {
        return false;
    }
    Vec3 v = velocity();
    v.y = jump_speed;
    m_world.set_body_linear_velocity(m_body_id, v);
    m_env = CharacterEnvironment::InAir;
    return true;
}

void BulletCharacterController::set_ladder_input(float climb_speed)
{
    m_ladder_climb_speed = climb_speed;
}

void BulletCharacterController::depart_ladder()
{
    if (m_ladder_state == LadderState::Climbing) {
        m_ladder_state = LadderState::Depart;
        m_ladder_depart_cooldown = true;
        m_world.set_body_gravity_enabled(m_body_id, true);
    }
}

void BulletCharacterController::pre_step()
{
    const bool near_ladder = detect_ladder_surface();
    if (!near_ladder) {
        if (m_ladder_state != LadderState::None) {
            m_ladder_state = LadderState::None;
            m_world.set_body_gravity_enabled(m_body_id, true);
        }
        m_ladder_depart_cooldown = false;
    } else if (!m_ladder_depart_cooldown) {
        if (m_ladder_state != LadderState::Climbing) {
            m_ladder_state = LadderState::Climbing;
            m_world.set_body_gravity_enabled(m_body_id, false);
        }
    }

    if (m_ladder_state == LadderState::Climbing) {
        m_env = CharacterEnvironment::AtWall;
        m_world.set_body_linear_velocity(m_body_id, {m_desired_vx * 0.25f, m_ladder_climb_speed, m_desired_vz * 0.25f});
        return;
    }

    const bool grounded = detect_ground();
    m_env = grounded ? CharacterEnvironment::OnGround : CharacterEnvironment::InAir;
    if (grounded && (std::fabs(m_desired_vx) > 1e-4f || std::fabs(m_desired_vz) > 1e-4f)) {
        Vec3 v = velocity();
        v.x = m_desired_vx;
        v.z = m_desired_vz;
        m_world.set_body_linear_velocity(m_body_id, v);
    }
}

// ============================================================================
// BulletVehicleRig (CCar 4-wheel btHinge2Constraint parity)
// ============================================================================

BulletVehicleRig::BulletVehicleRig(BulletPhysicsWorld& world, const VehicleDesc& desc)
    : m_world(world)
{
    RigidBodyDesc chassis{};
    chassis.shape = ShapeKind::Box;
    chassis.half_extents = desc.chassis_half_extents;
    chassis.mass = desc.chassis_mass;
    chassis.position = desc.start_position;
    chassis.material_idx = desc.chassis_material_idx;
    chassis.linear_damping = 0.05f;
    chassis.angular_damping = 0.25f;
    chassis.disable_deactivation = true;
    m_chassis_id = m_world.create_rigid_body(chassis);

    const float wx = desc.chassis_half_extents.x + desc.wheel_width * 0.6f;
    const float wy = -desc.chassis_half_extents.y - desc.suspension_travel * 0.35f;
    const float wz = desc.chassis_half_extents.z * 0.72f;

    const Vec3 offsets[4] = {
        {-wx, wy,  wz}, // Front-Left
        { wx, wy,  wz}, // Front-Right
        {-wx, wy, -wz}, // Rear-Left
        { wx, wy, -wz}, // Rear-Right
    };

    for (int i = 0; i < 4; ++i) {
        RigidBodyDesc wheel{};
        wheel.shape = ShapeKind::Sphere; // Smooth rolling sphere avoids cylinder edge-snagging on curbs
        wheel.half_extents = {desc.wheel_radius, desc.wheel_radius, desc.wheel_radius};
        wheel.mass = desc.wheel_mass;
        wheel.position = {
            desc.start_position.x + offsets[i].x,
            desc.start_position.y + offsets[i].y,
            desc.start_position.z + offsets[i].z,
        };
        wheel.material_idx = desc.wheel_material_idx;
        wheel.angular_damping = 0.1f;
        wheel.disable_deactivation = true;
        m_wheel_ids[i] = m_world.create_rigid_body(wheel);

        const float friction_mult = desc.wheel_friction_factor;
        m_world.set_body_contact_callback(
            m_wheel_ids[i],
            [friction_mult](const ContactEvent& /*ev*/, ResolvedContactSurface& surf) {
                surf.friction *= friction_mult;
            });

        m_joint_ids[i] = m_world.create_hinge2_wheel_joint(
            m_chassis_id,
            m_wheel_ids[i],
            wheel.position,
            {0.0f, 1.0f, 0.0f},
            {1.0f, 0.0f, 0.0f},
            desc.suspension_stiffness,
            desc.suspension_damping,
            -desc.suspension_travel,
            desc.suspension_travel * 0.5f);
    }
}

BulletVehicleRig::~BulletVehicleRig()
{
    for (int i = 0; i < 4; ++i) {
        if (m_wheel_ids[i] >= 0) {
            m_world.destroy_rigid_body(m_wheel_ids[i]);
            m_wheel_ids[i] = -1;
        }
    }
    if (m_chassis_id >= 0) {
        m_world.destroy_rigid_body(m_chassis_id);
        m_chassis_id = -1;
    }
}

void BulletVehicleRig::set_drive(float wheel_angular_vel, float max_torque)
{
    // Rear-wheel / AWD drive on wheels 2 & 3 (rear) and light assist on 0 & 1
    for (int i = 0; i < 4; ++i) {
        m_world.set_hinge2_drive(m_joint_ids[i], wheel_angular_vel, max_torque);
    }
}

void BulletVehicleRig::set_steer(float steer_angle_rad)
{
    m_world.set_hinge2_steer(m_joint_ids[0], steer_angle_rad);
    m_world.set_hinge2_steer(m_joint_ids[1], steer_angle_rad);
}

BodyState BulletVehicleRig::chassis_state() const
{
    return m_world.get_body_state(m_chassis_id);
}

bool BulletVehicleRig::all_finite_and_grounded(float max_abs_y) const
{
    const BodyState cs = m_world.get_body_state(m_chassis_id);
    if (!cs.valid || std::fabs(cs.position.y) > max_abs_y) {
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        const BodyState ws = m_world.get_body_state(m_wheel_ids[i]);
        if (!ws.valid || std::fabs(ws.position.y) > max_abs_y) {
            return false;
        }
    }
    return true;
}

} // namespace xray::physics::bullet
