#include "stdafx.h"

#ifdef XRAY_PHYSICS_USE_BULLET

#include "PHBulletIslandSolver.h"

#pragma warning(push)
#pragma warning(disable:4995)
#pragma warning(disable:4267)
#include "../3rd party/ode/ode/src/objects.h"
#include "../3rd party/ode/ode/src/joint.h"
#include "../3rd party/ode/include/ode/rotation.h"
#pragma warning(pop)

#include "bullet/bullet_physics_world.h"

#include <btBulletDynamicsCommon.h>
#include <BulletCollision/CollisionDispatch/btCollisionDispatcherMt.h>
#include <BulletCollision/CollisionShapes/btEmptyShape.h>
#include <BulletDynamics/ConstraintSolver/btSequentialImpulseConstraintSolverMt.h>
#include <BulletDynamics/Dynamics/btDiscreteDynamicsWorldMt.h>
#include <LinearMath/btThreads.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

namespace xray::physics::bullet {

namespace {

constexpr float kMaxLinearSpeed = 150.0f;
constexpr float kMaxAngularSpeed = 60.0f;
constexpr float kMaxErrorVel = 25.0f;

inline bool is_finite3(const btVector3& v) noexcept
{
    return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}

inline bool is_finite_q(const btQuaternion& q) noexcept
{
    return std::isfinite(q.x()) && std::isfinite(q.y()) &&
           std::isfinite(q.z()) && std::isfinite(q.w());
}

// Adapter translating any X-Ray ODE dxJoint (Contact with gamemtl.xr params, Ball,
// Hinge, Hinge2, Slider, AMotor, Universal, Fixed) directly into Bullet's
// btSequentialImpulseConstraintSolver Jacobian rows.
class OdeJointAdapterConstraint final : public btTypedConstraint {
public:
    OdeJointAdapterConstraint(
        dxJoint* joint,
        btRigidBody& rbA,
        btRigidBody& rbB,
        float est_normal_impulse)
        : btTypedConstraint(D6_SPRING_2_CONSTRAINT_TYPE, rbA, rbB)
        , m_joint(joint)
        , m_est_normal_impulse(est_normal_impulse)
    {
        if (m_joint && m_joint->feedback) {
            setJointFeedback(&m_bt_feedback);
        }
    }

    void getInfo1(btConstraintInfo1* info) override
    {
        info->m_numConstraintRows = 0;
        info->nub = 0;
        if (!m_joint || !m_joint->vtable || !m_joint->vtable->getInfo1) {
            return;
        }
        dxJoint::Info1 ode_info1{};
        m_joint->vtable->getInfo1(m_joint, &ode_info1);
        info->m_numConstraintRows = std::clamp(ode_info1.m, 0, 6);
        info->nub = std::clamp(ode_info1.nub, 0, info->m_numConstraintRows);
        m_last_rows = info->m_numConstraintRows;
    }

    void getInfo2(btConstraintInfo2* info) override
    {
        if (!m_joint || !m_joint->vtable || !m_joint->vtable->getInfo2 || m_last_rows <= 0) {
            return;
        }

        // CRITICAL: In ODE dxJoint::Info2, only J1l/J1a/J2l/J2a use rowskip;
        // c, cfm, lo, hi, and findex are contiguous stride-1 arrays of size m.
        // In Bullet btConstraintInfo2, all per-row fields are strided by info->rowskip.
        const dReal default_cfm = static_cast<dReal>(info->cfm[0]);
        dReal ode_c[6] = {0, 0, 0, 0, 0, 0};
        dReal ode_cfm[6] = {default_cfm, default_cfm, default_cfm, default_cfm, default_cfm, default_cfm};
        dReal ode_lo[6] = {-dInfinity, -dInfinity, -dInfinity, -dInfinity, -dInfinity, -dInfinity};
        dReal ode_hi[6] = { dInfinity,  dInfinity,  dInfinity,  dInfinity,  dInfinity,  dInfinity};
        int ode_findex[6] = {-1, -1, -1, -1, -1, -1};

        dxJoint::Info2 ode_info2{};
        ode_info2.fps = static_cast<dReal>(info->fps);
        ode_info2.erp = static_cast<dReal>(info->erp);
        ode_info2.J1l = reinterpret_cast<dReal*>(info->m_J1linearAxis);
        ode_info2.J1a = reinterpret_cast<dReal*>(info->m_J1angularAxis);
        ode_info2.J2l = reinterpret_cast<dReal*>(info->m_J2linearAxis);
        ode_info2.J2a = reinterpret_cast<dReal*>(info->m_J2angularAxis);
        ode_info2.rowskip = info->rowskip;
        ode_info2.c = ode_c;
        ode_info2.cfm = ode_cfm;
        ode_info2.lo = ode_lo;
        ode_info2.hi = ode_hi;
        ode_info2.findex = ode_findex;

        m_joint->vtable->getInfo2(m_joint, &ode_info2);

        const int s = info->rowskip;
        const btScalar dt = (info->fps > btScalar(1e-6)) ? (btScalar(1) / info->fps) : btScalar(0.01);
        constexpr float kHugeLimit = 1e18f;

        for (int r = 0; r < m_last_rows; ++r) {
            const int off = r * s;

            // Detect degenerate zero-Jacobian row before Bullet divides by J*M^-1*J^T
            const btScalar* j1l = info->m_J1linearAxis + off;
            const btScalar* j1a = info->m_J1angularAxis + off;
            const btScalar* j2l = info->m_J2linearAxis + off;
            const btScalar* j2a = info->m_J2angularAxis + off;
            const btScalar j_norm2 =
                j1l[0] * j1l[0] + j1l[1] * j1l[1] + j1l[2] * j1l[2] +
                j1a[0] * j1a[0] + j1a[1] * j1a[1] + j1a[2] * j1a[2] +
                j2l[0] * j2l[0] + j2l[1] * j2l[1] + j2l[2] * j2l[2] +
                j2a[0] * j2a[0] + j2a[1] * j2a[1] + j2a[2] * j2a[2];
            if (!std::isfinite(j_norm2) || j_norm2 < btScalar(1e-10)) {
                info->m_constraintError[off] = btScalar(0);
                info->cfm[off] = btScalar(1e-5);
                info->m_lowerLimit[off] = btScalar(0);
                info->m_upperLimit[off] = btScalar(0);
                continue;
            }

            // Scatter RHS error velocity with deep-penetration clamp
            const float err = static_cast<float>(ode_c[r]);
            info->m_constraintError[off] = std::isfinite(err)
                ? btScalar(std::clamp(err, -kMaxErrorVel, kMaxErrorVel))
                : btScalar(0);

            // Scatter CFM clamped to Bullet's stable dimensionless compliance range
            const float cfm = static_cast<float>(ode_cfm[r]);
            info->cfm[off] = (std::isfinite(cfm) && cfm >= 0.0f)
                ? btScalar(std::clamp(cfm, 0.0f, 0.1f))
                : btScalar(1e-6);

            // Scatter lower/upper limits converting ODE FORCE (N) to Bullet IMPULSE (N*dt)
            if (ode_findex[r] >= 0) {
                const float mu_lo = static_cast<float>(ode_lo[r]);
                const float mu_hi = static_cast<float>(ode_hi[r]);
                if (!std::isfinite(mu_lo) || std::fabs(mu_lo) >= kHugeLimit) {
                    info->m_lowerLimit[off] = -SIMD_INFINITY;
                } else {
                    info->m_lowerLimit[off] = btScalar(mu_lo * m_est_normal_impulse);
                }
                if (!std::isfinite(mu_hi) || std::fabs(mu_hi) >= kHugeLimit) {
                    info->m_upperLimit[off] = SIMD_INFINITY;
                } else {
                    info->m_upperLimit[off] = btScalar(mu_hi * m_est_normal_impulse);
                }
            } else {
                const float lo = static_cast<float>(ode_lo[r]);
                const float hi = static_cast<float>(ode_hi[r]);
                if (!std::isfinite(lo) || lo <= -kHugeLimit) {
                    info->m_lowerLimit[off] = -SIMD_INFINITY;
                } else {
                    info->m_lowerLimit[off] = btScalar(lo) * dt;
                }
                if (!std::isfinite(hi) || hi >= kHugeLimit) {
                    info->m_upperLimit[off] = SIMD_INFINITY;
                } else {
                    info->m_upperLimit[off] = btScalar(hi) * dt;
                }
            }
        }
    }

    void setParam(int /*num*/, btScalar /*value*/, int /*axis*/) override {}
    btScalar getParam(int /*num*/, int /*axis*/) const override { return btScalar(0); }

    void sync_feedback_to_ode() const
    {
        if (!m_joint || !m_joint->feedback) {
            return;
        }
        dJointFeedback* fb = m_joint->feedback;
        fb->f1[0] = static_cast<dReal>(m_bt_feedback.m_appliedForceBodyA.x());
        fb->f1[1] = static_cast<dReal>(m_bt_feedback.m_appliedForceBodyA.y());
        fb->f1[2] = static_cast<dReal>(m_bt_feedback.m_appliedForceBodyA.z());
        fb->t1[0] = static_cast<dReal>(m_bt_feedback.m_appliedTorqueBodyA.x());
        fb->t1[1] = static_cast<dReal>(m_bt_feedback.m_appliedTorqueBodyA.y());
        fb->t1[2] = static_cast<dReal>(m_bt_feedback.m_appliedTorqueBodyA.z());
        fb->f2[0] = static_cast<dReal>(m_bt_feedback.m_appliedForceBodyB.x());
        fb->f2[1] = static_cast<dReal>(m_bt_feedback.m_appliedForceBodyB.y());
        fb->f2[2] = static_cast<dReal>(m_bt_feedback.m_appliedForceBodyB.z());
        fb->t2[0] = static_cast<dReal>(m_bt_feedback.m_appliedTorqueBodyB.x());
        fb->t2[1] = static_cast<dReal>(m_bt_feedback.m_appliedTorqueBodyB.y());
        fb->t2[2] = static_cast<dReal>(m_bt_feedback.m_appliedTorqueBodyB.z());
    }

private:
    dxJoint* m_joint = nullptr;
    float m_est_normal_impulse = 1.0f;
    int m_last_rows = 0;
    btJointFeedback m_bt_feedback{};
};

struct SolverContext {
    struct ActiveBodyBinding {
        dxBody* ode_body = nullptr;
        std::unique_ptr<btRigidBody> bt_body;
    };

    std::unique_ptr<btCollisionConfiguration> collision_config;
    std::unique_ptr<btCollisionDispatcher> dispatcher_st;
    std::unique_ptr<btBroadphaseInterface> broadphase_st;
    std::unique_ptr<btConstraintSolver> solver_st;
    std::unique_ptr<btDiscreteDynamicsWorld> world_st;

    std::unique_ptr<btCollisionDispatcher> dispatcher_mt;
    std::unique_ptr<btBroadphaseInterface> broadphase_mt;
    std::unique_ptr<btConstraintSolverPoolMt> solver_pool_mt;
    std::unique_ptr<btConstraintSolver> solver_mt;
    std::unique_ptr<btDiscreteDynamicsWorld> world_mt;

    std::unique_ptr<btEmptyShape> empty_shape;
    std::vector<ActiveBodyBinding> bindings;
    std::unordered_map<dxBody*, btRigidBody*> ode_to_bt;
    std::vector<std::unique_ptr<OdeJointAdapterConstraint>> constraints;
    bool mt_init_attempted = false;
    bool scheduler_acquired = false;

    ~SolverContext()
    {
        shutdown();
    }

    void init()
    {
        if (world_st) {
            return;
        }
        collision_config = std::make_unique<btDefaultCollisionConfiguration>();
        broadphase_st = std::make_unique<btDbvtBroadphase>();
        dispatcher_st = std::make_unique<btCollisionDispatcher>(collision_config.get());
        solver_st = std::make_unique<btSequentialImpulseConstraintSolver>();
        world_st = std::make_unique<btDiscreteDynamicsWorld>(
            dispatcher_st.get(),
            broadphase_st.get(),
            solver_st.get(),
            collision_config.get());

        empty_shape = std::make_unique<btEmptyShape>();
    }

    btDiscreteDynamicsWorld* ensure_mt()
    {
        if (!world_mt && !mt_init_attempted) {
            mt_init_attempted = true;
            const int num_threads = acquire_bullet_task_scheduler();
            scheduler_acquired = true;
            if (btGetTaskScheduler() != nullptr && num_threads > 1) {
                dispatcher_mt = std::make_unique<btCollisionDispatcherMt>(collision_config.get(), 40);
                broadphase_mt = std::make_unique<btDbvtBroadphase>();
                solver_pool_mt = std::make_unique<btConstraintSolverPoolMt>(num_threads);
                solver_mt = std::make_unique<btSequentialImpulseConstraintSolverMt>();
                world_mt = std::make_unique<btDiscreteDynamicsWorldMt>(
                    dispatcher_mt.get(),
                    broadphase_mt.get(),
                    solver_pool_mt.get(),
                    solver_mt.get(),
                    collision_config.get());
            }
        }
        return world_mt ? world_mt.get() : world_st.get();
    }

    void shutdown()
    {
        constraints.clear();
        bindings.clear();
        ode_to_bt.clear();
        world_mt.reset();
        solver_mt.reset();
        solver_pool_mt.reset();
        broadphase_mt.reset();
        dispatcher_mt.reset();
        world_st.reset();
        empty_shape.reset();
        solver_st.reset();
        broadphase_st.reset();
        dispatcher_st.reset();
        collision_config.reset();
        mt_init_attempted = false;
        if (scheduler_acquired) {
            release_bullet_task_scheduler();
            scheduler_acquired = false;
        }
    }
};

SolverContext& get_ctx()
{
    static SolverContext s_ctx;
    return s_ctx;
}

} // namespace

void PHBulletIslandSolver::Initialize()
{
    get_ctx().init();
}

void PHBulletIslandSolver::Shutdown()
{
    get_ctx().shutdown();
}

void PHBulletIslandSolver::StepIsland(dxWorld* island, dReal step)
{
    if (!island || !island->firstbody || !(step > 0.0f)) {
        return;
    }

    SolverContext& ctx = get_ctx();
    if (!ctx.world_st) {
        ctx.init();
    }

    const bool use_mt = (island->nb >= 24 || island->nj >= 48);
    btDiscreteDynamicsWorld* world = use_mt ? ctx.ensure_mt() : ctx.world_st.get();
    const btVector3 gravity(
        static_cast<btScalar>(dxWorld::gravity[0]),
        static_cast<btScalar>(dxWorld::gravity[1]),
        static_cast<btScalar>(dxWorld::gravity[2]));
    world->setGravity(gravity);

    btContactSolverInfo& sinfo = world->getSolverInfo();
    sinfo.m_numIterations = std::max(8, dxWorld::qs.num_iterations);
    sinfo.m_splitImpulse = 1;
    sinfo.m_splitImpulsePenetrationThreshold = btScalar(-0.02);
    sinfo.m_erp = btScalar(std::clamp(static_cast<float>(dxWorld::global_erp), 0.05f, 0.8f));
    sinfo.m_erp2 = btScalar(0.2);
    sinfo.m_damping = btScalar(1.0);
    sinfo.m_globalCfm = btScalar(std::clamp(static_cast<float>(dxWorld::global_cfm), 1e-6f, 0.1f));
    sinfo.m_solverMode |= SOLVER_USE_WARMSTARTING | SOLVER_USE_2_FRICTION_DIRECTIONS;

    ctx.bindings.clear();
    ctx.ode_to_bt.clear();
    ctx.constraints.clear();
    ctx.bindings.reserve(static_cast<size_t>(std::max(1, island->nb)));
    ctx.ode_to_bt.reserve(static_cast<size_t>(std::max(1, island->nb)));

    for (dxBody* b = island->firstbody; b; b = static_cast<dxBody*>(b->next)) {
        if (b->flags & dxBodyDisabled) {
            continue;
        }
        const float mass = std::max(1e-4f, static_cast<float>(b->mass.mass));
        const btVector3 inertia(
            btScalar(std::max(1e-4f, static_cast<float>(b->mass.I[0]))),
            btScalar(std::max(1e-4f, static_cast<float>(b->mass.I[5]))),
            btScalar(std::max(1e-4f, static_cast<float>(b->mass.I[10]))));

        btRigidBody::btRigidBodyConstructionInfo info(btScalar(mass), nullptr, ctx.empty_shape.get(), inertia);
        auto rb = std::make_unique<btRigidBody>(info);

        btQuaternion q(
            static_cast<btScalar>(b->q[1]),
            static_cast<btScalar>(b->q[2]),
            static_cast<btScalar>(b->q[3]),
            static_cast<btScalar>(b->q[0]));
        if (!is_finite_q(q) || q.length2() < btScalar(1e-12)) {
            q = btQuaternion::getIdentity();
        } else {
            q.normalize();
        }

        btVector3 pos(
            static_cast<btScalar>(b->pos[0]),
            static_cast<btScalar>(b->pos[1]),
            static_cast<btScalar>(b->pos[2]));
        if (!is_finite3(pos)) {
            pos.setZero();
        }

        btTransform xf;
        xf.setOrigin(pos);
        xf.setRotation(q);
        // setCenterOfMassTransform updates both worldTransform and m_invInertiaTensorWorld
        rb->setCenterOfMassTransform(xf);
        rb->setInterpolationWorldTransform(xf);

        btVector3 lvel(
            static_cast<btScalar>(b->lvel[0]),
            static_cast<btScalar>(b->lvel[1]),
            static_cast<btScalar>(b->lvel[2]));
        btVector3 avel(
            static_cast<btScalar>(b->avel[0]),
            static_cast<btScalar>(b->avel[1]),
            static_cast<btScalar>(b->avel[2]));
        rb->setLinearVelocity(is_finite3(lvel) ? lvel : btVector3(0, 0, 0));
        rb->setAngularVelocity(is_finite3(avel) ? avel : btVector3(0, 0, 0));
        rb->setActivationState(DISABLE_DEACTIVATION);
        rb->setCollisionFlags(rb->getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);

        // Add with group=0, mask=0 so Bullet broadphase skips proxy collision (X-Ray already built contacts)
        world->addRigidBody(rb.get(), 0, 0);

        if (b->flags & dxBodyNoGravity) {
            rb->setGravity(btVector3(0, 0, 0));
        } else {
            rb->setGravity(gravity);
        }

        btVector3 facc(
            static_cast<btScalar>(b->facc[0]),
            static_cast<btScalar>(b->facc[1]),
            static_cast<btScalar>(b->facc[2]));
        btVector3 tacc(
            static_cast<btScalar>(b->tacc[0]),
            static_cast<btScalar>(b->tacc[1]),
            static_cast<btScalar>(b->tacc[2]));
        if (is_finite3(facc)) {
            rb->applyCentralForce(facc);
        }
        if (is_finite3(tacc)) {
            rb->applyTorque(tacc);
        }

        ctx.ode_to_bt[b] = rb.get();
        ctx.bindings.push_back({b, std::move(rb)});
    }

    if (ctx.bindings.empty()) {
        return;
    }

    ctx.constraints.reserve(static_cast<size_t>(std::max(1, island->nj)));

    const float dt = static_cast<float>(step);
    const float g_mag = std::max(1.0f, static_cast<float>(gravity.length()));

    for (dxJoint* j = island->firstjoint; j; j = static_cast<dxJoint*>(j->next)) {
        dxBody* b0 = j->node[0].body;
        dxBody* b1 = j->node[1].body;

        btRigidBody* rb0 = nullptr;
        btRigidBody* rb1 = nullptr;
        if (b0) {
            auto it = ctx.ode_to_bt.find(b0);
            if (it != ctx.ode_to_bt.end()) rb0 = it->second;
        }
        if (b1) {
            auto it = ctx.ode_to_bt.find(b1);
            if (it != ctx.ode_to_bt.end()) rb1 = it->second;
        }
        if (!rb0 && !rb1) {
            continue;
        }
        btRigidBody& refA = rb0 ? *rb0 : btTypedConstraint::getFixedBody();
        btRigidBody& refB = rb1 ? *rb1 : btTypedConstraint::getFixedBody();

        float inv_m_sum = 0.0f;
        if (rb0) inv_m_sum += static_cast<float>(rb0->getInvMass());
        if (rb1) inv_m_sum += static_cast<float>(rb1->getInvMass());
        const float eff_mass = (inv_m_sum > 1e-6f) ? (1.0f / inv_m_sum) : 10.0f;

        // Estimate normal impulse (N*s) for Coulomb friction rows
        float est_normal_impulse = eff_mass * g_mag * dt;
        if (j->vtable && j->vtable->typenum == dJointTypeContact) {
            const auto* cj = static_cast<const dxJointContact*>(j);
            const float sign = (j->flags & dJOINT_REVERSE) ? -1.0f : 1.0f;
            const btVector3 n(
                btScalar(sign * cj->contact.geom.normal[0]),
                btScalar(sign * cj->contact.geom.normal[1]),
                btScalar(sign * cj->contact.geom.normal[2]));

            btVector3 v0(0, 0, 0);
            btVector3 v1(0, 0, 0);
            if (rb0) {
                v0 = rb0->getLinearVelocity() + rb0->getTotalForce() * rb0->getInvMass() * btScalar(dt);
                if (b0 && !(b0->flags & dxBodyNoGravity)) v0 += gravity * btScalar(dt);
            }
            if (rb1) {
                v1 = rb1->getLinearVelocity() + rb1->getTotalForce() * rb1->getInvMass() * btScalar(dt);
                if (b1 && !(b1->flags & dxBodyNoGravity)) v1 += gravity * btScalar(dt);
            }
            const float approach = static_cast<float>(-(v0 - v1).dot(n));
            const float depth = std::max(0.0f, static_cast<float>(cj->contact.geom.depth));
            const float erp = (cj->contact.surface.mode & dContactSoftERP)
                ? static_cast<float>(cj->contact.surface.soft_erp)
                : static_cast<float>(dxWorld::global_erp);
            const float pen_vel = std::min(kMaxErrorVel, erp * depth / std::max(1e-4f, dt));
            const float req_dv = std::max(0.0f, approach + pen_vel);
            est_normal_impulse = eff_mass * req_dv;
        }

        auto c = std::make_unique<OdeJointAdapterConstraint>(j, refA, refB, est_normal_impulse);
        world->addConstraint(c.get(), true);
        ctx.constraints.push_back(std::move(c));
    }

    world->stepSimulation(btScalar(step), 0, btScalar(step));

    // Sync solved constraint feedbacks back to ODE
    for (auto& c : ctx.constraints) {
        c->sync_feedback_to_ode();
        world->removeConstraint(c.get());
    }
    ctx.constraints.clear();

    // Sync solved body poses & velocities back to ODE with NaN/Inf & velocity-limit protection
    const btScalar max_lin2 = btScalar(kMaxLinearSpeed * kMaxLinearSpeed);
    const btScalar max_ang2 = btScalar(kMaxAngularSpeed * kMaxAngularSpeed);

    for (auto& binding : ctx.bindings) {
        dxBody* b = binding.ode_body;
        btRigidBody* rb = binding.bt_body.get();

        const btTransform& xf = rb->getWorldTransform();
        const btVector3& p = xf.getOrigin();
        btQuaternion q = xf.getRotation();
        btVector3 lv = rb->getLinearVelocity();
        btVector3 av = rb->getAngularVelocity();

        if (is_finite3(p)) {
            b->pos[0] = static_cast<dReal>(p.x());
            b->pos[1] = static_cast<dReal>(p.y());
            b->pos[2] = static_cast<dReal>(p.z());
        }
        if (is_finite_q(q) && q.length2() > btScalar(1e-12)) {
            q.normalize();
            b->q[0] = static_cast<dReal>(q.w());
            b->q[1] = static_cast<dReal>(q.x());
            b->q[2] = static_cast<dReal>(q.y());
            b->q[3] = static_cast<dReal>(q.z());
            dQtoR(b->q, b->R);
        }
        if (is_finite3(lv)) {
            if (lv.length2() > max_lin2) {
                lv = lv.normalized() * btScalar(kMaxLinearSpeed);
            }
            b->lvel[0] = static_cast<dReal>(lv.x());
            b->lvel[1] = static_cast<dReal>(lv.y());
            b->lvel[2] = static_cast<dReal>(lv.z());
        } else {
            b->lvel[0] = b->lvel[1] = b->lvel[2] = 0;
        }
        if (is_finite3(av)) {
            if (av.length2() > max_ang2) {
                av = av.normalized() * btScalar(kMaxAngularSpeed);
            }
            b->avel[0] = static_cast<dReal>(av.x());
            b->avel[1] = static_cast<dReal>(av.y());
            b->avel[2] = static_cast<dReal>(av.z());
        } else {
            b->avel[0] = b->avel[1] = b->avel[2] = 0;
        }

        // Clear ODE force & torque accumulators (matching dWorldStep / dWorldQuickStep contract)
        b->facc[0] = b->facc[1] = b->facc[2] = 0;
        b->tacc[0] = b->tacc[1] = b->tacc[2] = 0;

        // CRITICAL: Notify all attached ODE geoms so collision space AABBs stay synchronized (matches dxStepBody)
        for (dGeomID geom = b->geom; geom; geom = dGeomGetBodyNext(geom)) {
            dGeomMoved(geom);
        }

        world->removeRigidBody(rb);
    }
    ctx.bindings.clear();
    ctx.ode_to_bt.clear();
}

} // namespace xray::physics::bullet

#endif // XRAY_PHYSICS_USE_BULLET
