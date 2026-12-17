#pragma once

#ifdef XRAY_PHYSICS_USE_BULLET

#include "../3rd party/ode/include/ode/common.h"

struct dxWorld;

namespace xray::physics::bullet {

// Replaces ODE 2005 dWorldStep / dWorldQuickStep inside CPHIsland::Step with
// Bullet's btSoftRigidDynamicsWorld + btSequentialImpulseConstraintSolver,
// preserving 100% of X-Ray's gamemtl.xr contacts, xrGame callbacks, and joints.
class PHBulletIslandSolver {
public:
    static void Initialize();
    static void Shutdown();
    static void StepIsland(dxWorld* island, dReal step);
};

} // namespace xray::physics::bullet

#endif // XRAY_PHYSICS_USE_BULLET
