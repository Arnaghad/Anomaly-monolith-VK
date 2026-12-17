# Stage H5 Plan — ODE → Bullet Physics & `btOptimizedBvh` Modernization

## Goals
Eliminate legacy ODE 2005 solver instability (ragdoll explosions, jammed props, flying vehicles) while preserving 100% Anomaly gameplay feel, `gamemtl.xr` material behavior, and instant compile-time/runtime rollback to ODE.

## CMake Switches
- `XRAY_PHYSICS_USE_BULLET` (default `ON`): enables Bullet Physics (`btSoftRigidDynamicsWorld`) backend behind `xrPhysics` (`-DXRAY_PHYSICS_USE_BULLET=OFF` restores pure legacy ODE).
- `XRAY_COLLISION_USE_BULLET_BVH` (default `OFF`): enables multithreaded `btOptimizedBvh` query backend in `xrCDB` as an alternative to `OPCODE`.
- `XRAY_USE_SYSTEM_BULLET` (default `ON` on native Linux when `pkg-config bullet` is present; falls back to vendored minimal Bullet 3.25 in `src/3rd party/bullet3` for MinGW-w64 cross-compile and Windows builds).

## Architecture

### 1. Cross-Platform Bullet Runtime (`src/xrPhysics/bullet/` → `xrPhysics_bullet`)
- `bullet_material_matrix.h/.cpp`:
  - `gamemtl.xr` binary chunk loader + material table (`SGameMtl`-compatible physics/ballistic fields: friction, spring, damping, bounce, bounce_vel, shoot_factor, density_factor, flags `flPassable`, `flBounceable`, `flClimable`, `flSlowDown`, `flLiquid`, `flNoRicoshet`).
  - Material-pair contact parameter resolver (`mu = f1*f2`, ERP/CFM from spring/damping, restitution & velocity threshold, passable skip, liquid/slowdown drag).
  - Bullet `gContactAddedCallback` & per-object callback hooks.
  - Ballistic penetration/ricochet solver mirroring `CBulletManager::ObjectHit`.
- `bullet_physics_world.h/.cpp`:
  - `btSoftRigidDynamicsWorld` + `btSoftBodyRigidBodyCollisionConfiguration` + `btCollisionDispatcher` + `btDbvtBroadphase` + `btSequentialImpulseConstraintSolver` (split-impulse, warm-starting, NaN/Inf velocity clamping).
  - Rigid bodies, compound/mesh shapes, soft-body ropes, joints (`Ball`, `Hinge`, `Hinge2`/Wheel, `Slider`, `Generic6DofSpring2`/Ragdoll).
  - `BulletCharacterController` (`CPHCharacter` standing/crouching box resize with ceiling clearance, jump height parity, `CElevatorState` `flClimable` ladder climbing).
  - `BulletVehicleRig` (`CCar` 4-wheel `btHinge2Constraint` chassis with suspension + driven/steered wheels).
- `bullet_cdb_bvh.h/.cpp`:
  - Lock-free multithreaded `btOptimizedBvh` mesh query engine supporting `ray_query` (`OPT_ONLYNEAREST`, `OPT_ONLYFIRST`, `OPT_CULL`), `box_query` (AABB/OBB + SAT `OPT_FULL_TEST`), and `frustum_query` (frustum AABB + polygon clip `OPT_FULL_TEST`).

### 2. Engine Integration (`src/xrPhysics/` & `src/xrCDB/`)
- `src/xrPhysics/PHBulletIslandSolver.h/.cpp`:
  - Hooks into `CPHIsland::Step(dReal step)` and `CPHWorld` under `XRAY_PHYSICS_USE_BULLET` (plus runtime cvar `ph_use_bullet` for instant switching).
  - Translates active `dxBody` + `dxJoint` (Ball, Hinge, Hinge2, Slider, AMotor, Universal, Fixed) + `dxJointContact` (with X-Ray's `gamemtl.xr` contact parameters and `xrGame` callbacks intact) into `btSoftRigidDynamicsWorld`, solves stably with split-impulse & velocity sanitization, and syncs updated poses, velocities, and joint feedbacks back to ODE structs.
- `src/xrCDB/`:
  - Optional `btOptimizedBvh` index inside `CDB::MODEL` under `XRAY_COLLISION_USE_BULLET_BVH`, wired into `MODEL::build_internal`, `COLLIDER::ray_query`, `COLLIDER::box_query`, and `COLLIDER::frustum_query`.

### 3. Parity Contract Tests (`tests/`)
- `tests/h5_physics_bullet_parity_contract.cpp`:
  1. World & freefall parity (ODE vs Bullet).
  2. `gamemtl.xr` contact matrix (friction, bounce threshold, spring/damping ERP/CFM, `flPassable`, `flSlowDown`/`flLiquid`, custom callback veto, `gamemtl.xr` binary round-trip).
  3. `CPHCharacter` jump apex height & crouch/stand ceiling check.
  4. Ladder climbing (`CElevatorState` / `flClimable`).
  5. Grenade bounce & contact callback (`CGrenade`).
  6. Multi-bone ragdoll drop & explosive impulse stability (no explosions/NaN).
  7. 4-wheel `CCar` drive, steering, and curb stability (no flying car).
  8. Bullet penetration & ricochet (`CBulletManager` + `gamemtl.xr`).
  9. `btSoftRigidDynamicsWorld` soft-body coexistence.
- `tests/h5_cdb_bullet_bvh_parity_contract.cpp`:
  1. `ray_query`, `box_query`, `frustum_query` exact parity vs reference oracle.
  2. 8-thread concurrent lock-free query stress test.
  3. Large-mesh (10k+ triangles) build & query performance check.

## Verification Matrix
1. `linux-x64-pal-release`: configure, build, and run full `ctest` suite (`h1_*`..`h5_*`).
2. `windows-x64-cross-release` (`XRAY_PHYSICS_USE_BULLET=ON`, `XRAY_COLLISION_USE_BULLET_BVH=ON`): build `xrPhysics`, `xrCDB`, `xrEngine.exe`.
3. `windows-x64-cross-release` rollback check (`XRAY_PHYSICS_USE_BULLET=OFF`, `XRAY_COLLISION_USE_BULLET_BVH=OFF`): verify pure ODE/OPCODE build remains green.
