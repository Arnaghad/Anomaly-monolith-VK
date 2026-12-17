#include "../src/xrGame/npc_torch_motion.h"

#include <cstdio>
#include <cstdlib>

namespace
{
void check(bool ok, const char* message)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

Fmatrix sample(npc_torch_motion& motion, u32 ms, float yaw, float x = 0.f)
{
    Fmatrix guide;
    guide.setHPB(yaw, 0.f, 0.f);
    guide.c.set(x, 1.7f, 0.f);
    motion.update(guide, ms);
    check(guide.c.x == x && guide.c.y == 1.7f, "light stays on the moving head");
    check(std::abs(guide.k.square_magnitude() - 1.f) < 1e-5f &&
        std::abs(guide.i.dotproduct(guide.k)) < 1e-5f, "stable beam basis");
    return guide;
}
}

int main()
{
    npc_torch_motion motion;
    sample(motion, 0, 0.f);
    auto step = sample(motion, 16, 1.f, 0.1f);
    check(step.k.z > 0.95f && step.k.z < 0.999f, "a sudden pose change turns the beam gradually");
    auto coarse = sample(motion, 64, 1.f);
    motion.reset();
    sample(motion, 0, 0.f);
    for (u32 t = 8; t < 64; t += 8)
        sample(motion, t, 1.f);
    check(coarse.k.distance_to(sample(motion, 64, 1.f).k) < 0.002f, "same response at different frame rates");

    motion.reset();
    auto start = sample(motion, 100, 3.13f);
    auto turn = sample(motion, 116, -3.13f);
    check(start.k.z < -0.999f && turn.k.z < -0.999f, "switch-on and shortest turn across yaw wrap");
    check(sample(motion, 132, 0.f, 10.f).k.z > 0.999f, "teleport resets filter");
    check(sample(motion, 500, 3.13f, 10.f).k.z < -0.999f, "resume without stale motion");

    motion.reset();
    sample(motion, 0, 0.f);
    for (u32 frame = 1; frame <= 60; ++frame)
    {
        auto beam = sample(motion, frame * 16, frame % 2 ? 0.1f : -0.1f);
        check(std::abs(beam.k.x) < 0.025f, "suppress alternating head jitter");
    }
}
