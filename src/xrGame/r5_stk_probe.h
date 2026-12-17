#pragma once
// [r5-hot] lightweight phase timers for scheduled-object profiling (-parity-probe sample frames only).
// Cost outside sample frames: one bool load per scope.
extern ENGINE_API bool g_r5_stk_sample;
extern ENGINE_API double g_r5_stk_ms[12];
extern ENGINE_API u32 g_r5_stk_count;
extern ENGINE_API void r5_lua_note(u32 kind, char const* name, double ms); // kind: 0=evaluator, 1=action

namespace r5_probe
{
enum stk_slot : u32
{
	slot_vis = 0, slot_mem, slot_inh, slot_think, slot_lua_look, slot_inv, slot_phys, slot_touch,
	slot_binder, slot_act_lua, slot_eval_lua
};

struct StkPhase
{
	u32 slot;
	u64 t0;
	char const* name;
	explicit StkPhase(u32 s, char const* n = nullptr) : slot(s), t0(g_r5_stk_sample ? CPU::QPC() : 0), name(n) {}
	void stop()
	{
		if (t0)
		{
			double const ms = double(CPU::QPC() - t0) * 1000.0 / double(CPU::qpc_freq);
			g_r5_stk_ms[slot] += ms;
			if (name)
				r5_lua_note(slot == slot_eval_lua ? 0u : 1u, name, ms);
			t0 = 0;
		}
	}
	~StkPhase() { stop(); }
};
}
