#include "stdafx.h"
#include "xrSheduler.h"
#include "xr_object.h"
#include <chrono>
#include <cstring>
#include <algorithm>

//#define DEBUG_SCHEDULER

float psShedulerCurrent = 1.5f;
float psShedulerTarget = 1.5f;
const float psShedulerReaction = 0.1f;
BOOL g_bSheduleInProgress = FALSE;

ENGINE_API char g_r5_hot_shd[256] = {};
ENGINE_API char g_r5_hot_stk[200] = {};
ENGINE_API bool g_r5_stk_sample = false;
ENGINE_API double g_r5_stk_ms[12] = {};
ENGINE_API u32 g_r5_stk_count = 0;
ENGINE_API char g_r5_hot_lua[300] = {};
namespace
{
struct LuaNameSlot
{
	char name[40];
	double ms;
	u32 n;
	u32 kind;
};
LuaNameSlot g_lua_slots[32] = {};
u32 g_lua_used = 0;
}
ENGINE_API void r5_lua_note(u32 kind, char const* name, double ms)
{
	if (!name) name = "?";
	for (u32 i = 0; i < g_lua_used; ++i)
		if (g_lua_slots[i].kind == kind && std::strncmp(g_lua_slots[i].name, name, sizeof(g_lua_slots[i].name) - 1) == 0)
		{
			g_lua_slots[i].ms += ms;
			++g_lua_slots[i].n;
			return;
		}
	if (g_lua_used < 32u)
	{
		LuaNameSlot& s = g_lua_slots[g_lua_used++];
		std::strncpy(s.name, name, sizeof(s.name) - 1);
		s.name[sizeof(s.name) - 1] = '\0';
		s.ms = ms; s.n = 1; s.kind = kind;
	}
}

namespace
{
struct HotSlot
{
	char const* name;
	double ms;
	u32 count;
};

void accumulate_hot(HotSlot* slots, u32& used, u32 cap, char const* name, double dt_ms)
{
	if (!name)
		name = "?";
	for (u32 i = 0; i < used; ++i)
	{
		if (slots[i].name == name || std::strcmp(slots[i].name, name) == 0)
		{
			slots[i].ms += dt_ms;
			slots[i].count++;
			return;
		}
	}
	if (used < cap)
	{
		slots[used++] = {name, dt_ms, 1u};
	}
	else
	{
		u32 min_i = 0;
		for (u32 i = 1; i < cap; ++i)
			if (slots[i].ms < slots[min_i].ms)
				min_i = i;
		if (dt_ms > slots[min_i].ms)
			slots[min_i] = {name, dt_ms, 1u};
	}
}
	HotSlot g_shd_slots[16] = {};
	u32 g_shd_used = 0;
	double g_shd_step_ms = 0.0;
} // namespace

//-------------------------------------------------------------------------------------
void CSheduler::Initialize()
{
	m_current_step_obj = NULL;
	m_processing_now = false;
}

void CSheduler::Destroy()
{
	internal_Registration();

	for (u32 it = 0; it < Items.size(); it++)
	{
		if (0 == Items[it].Object)
		{
			Items.erase(Items.begin() + it);
			it--;
		}
	}
#ifdef DEBUG
    if (!Items.empty())
    {
        string1024 _objects;
        _objects[0] = 0;

        Msg("! Sheduler work-list is not empty");
        for (u32 it = 0; it < Items.size(); it++)
            Msg("%s", Items[it].Object->shedule_Name().c_str());
    }
#endif // DEBUG
	ItemsRT.clear();
	Items.clear();
	ItemsProcessed.clear();
	Registration.clear();
}

void CSheduler::internal_Registration()
{
	for (u32 it = 0; it < Registration.size(); it++)
	{
		ItemReg& R = Registration[it];
		if (R.OP)
		{
			// register
			// search for paired "unregister"
			BOOL bFoundAndErased = FALSE;
			for (u32 pair = it + 1; pair < Registration.size(); pair++)
			{
				ItemReg& R_pair = Registration[pair];
				if ((!R_pair.OP) && (R_pair.Object == R.Object))
				{
					bFoundAndErased = TRUE;
					Registration.erase(Registration.begin() + pair);
					break;
				}
			}

			// register if non-paired
			if (!bFoundAndErased)
			{
#ifdef DEBUG_SCHEDULER
                Msg("SCHEDULER: internal register [%s][%x][%s]", *R.Object->shedule_Name(), R.Object, R.RT ? "true" : "false");
#endif // DEBUG_SCHEDULER
				internal_Register(R.Object, R.RT);
			}
#ifdef DEBUG_SCHEDULER
            else
                Msg("SCHEDULER: internal register skipped, because unregister found [%s][%x][%s]", "unknown", R.Object, R.RT ? "true" : "false");
#endif // DEBUG_SCHEDULER
		}
		else
		{
			// unregister
			internal_Unregister(R.Object, R.RT);
		}
	}
	Registration.clear();
}

void CSheduler::internal_Register(ISheduled* O, BOOL RT)
{
	VERIFY(!O->shedule.b_locked);
	if (RT)
	{
		// Fill item structure
		Item TNext;
		TNext.dwTimeForExecute = Device.dwTimeGlobal;
		TNext.dwTimeOfLastExecute = Device.dwTimeGlobal;
		TNext.Object = O;
		TNext.scheduled_name = O->shedule_Name();
		O->shedule.b_RT = TRUE;

		ItemsRT.push_back(TNext);
	}
	else
	{
		// Fill item structure
		Item TNext;
		TNext.dwTimeForExecute = Device.dwTimeGlobal;
		TNext.dwTimeOfLastExecute = Device.dwTimeGlobal;
		TNext.Object = O;
		TNext.scheduled_name = O->shedule_Name();
		O->shedule.b_RT = FALSE;

		// Insert into priority Queue
		Push(TNext);
	}
}

bool CSheduler::internal_Unregister(ISheduled* O, BOOL RT, bool warn_on_not_found)
{
	//the object may be already dead
	//VERIFY (!O->shedule.b_locked) ;
	if (RT)
	{
		for (u32 i = 0; i < ItemsRT.size(); i++)
		{
			if (ItemsRT[i].Object == O)
			{
#ifdef DEBUG_SCHEDULER
                Msg("SCHEDULER: internal unregister [%s][%x][%s]", "unknown", O, "true");
#endif // DEBUG_SCHEDULER
				ItemsRT.erase(ItemsRT.begin() + i);
				return (true);
			}
		}
	}
	else
	{
		for (u32 i = 0; i < Items.size(); i++)
		{
			if (Items[i].Object == O)
			{
#ifdef DEBUG_SCHEDULER
                Msg("SCHEDULER: internal unregister [%s][%x][%s]", *Items[i].scheduled_name, O, "false");
#endif // DEBUG_SCHEDULER
				Items[i].Object = NULL;
				return (true);
			}
		}
	}
	if (m_current_step_obj == O)
	{
#ifdef DEBUG_SCHEDULER
        Msg("SCHEDULER: internal unregister (self unregistering) [%x][%s]", O, "false");
#endif // DEBUG_SCHEDULER

		m_current_step_obj = NULL;
		return true;
	}

#ifdef DEBUG
    if (warn_on_not_found)
        Msg("! scheduled object %s tries to unregister but is not registered", *O->shedule_Name());
#endif // DEBUG

	return (false);
}

#ifdef DEBUG
bool CSheduler::Registered(ISheduled* object) const
{
    u32 count = 0;
    typedef xr_vector<Item> ITEMS;

    {
        ITEMS::const_iterator I = ItemsRT.begin();
        ITEMS::const_iterator E = ItemsRT.end();
        for (; I != E; ++I)
            if ((*I).Object == object)
            {
                // Msg ("0x%8x found in RT",object);
                count = 1;
                break;
            }
    }
    {
        ITEMS::const_iterator I = Items.begin();
        ITEMS::const_iterator E = Items.end();
        for (; I != E; ++I)
            if ((*I).Object == object)
            {
                // Msg ("0x%8x found in non-RT",object);
                VERIFY(!count);
                count = 1;
                break;
            }
    }

    {
        ITEMS::const_iterator I = ItemsProcessed.begin();
        ITEMS::const_iterator E = ItemsProcessed.end();
        for (; I != E; ++I)
            if ((*I).Object == object)
            {
                // Msg ("0x%8x found in process items",object);
                VERIFY(!count);
                count = 1;
                break;
            }
    }

    typedef xr_vector<ItemReg> ITEMS_REG;
    ITEMS_REG::const_iterator I = Registration.begin();
    ITEMS_REG::const_iterator E = Registration.end();
    for (; I != E; ++I)
    {
        if ((*I).Object == object)
        {
            if ((*I).OP)
            {
                // Msg ("0x%8x found in registration on register",object);
                VERIFY(!count);
                ++count;
            }
            else
            {
                // Msg ("0x%8x found in registration on UNregister",object);
                VERIFY(count == 1);
                --count;
            }
        }
    }

    if (!count && (m_current_step_obj == object))
    {
        VERIFY2(m_processing_now, "trying to unregister self unregistering object while not processing now");
        count = 1;
    }
    VERIFY(!count || (count == 1));
    return (count == 1);
}
#endif // DEBUG

void CSheduler::Register(ISheduled* A, BOOL RT)
{
#ifdef DEBUG
	VERIFY(!Registered(A));
#endif
	ItemReg R;
	R.OP = TRUE;
	R.RT = RT;
	R.Object = A;
	R.Object->shedule.b_RT = RT;

#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: register [%s][%x]", *A->shedule_Name(), A);
#endif // DEBUG_SCHEDULER

	Registration.push_back(R);
}

void CSheduler::Unregister(ISheduled* A)
{
#ifdef DEBUG
	VERIFY(Registered(A));
#endif
#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: unregister [%s][%x]", *A->shedule_Name(), A);
#endif // DEBUG_SCHEDULER

	if (m_processing_now)
	{
		if (internal_Unregister(A, A->shedule.b_RT, false))
			return;
	}

	ItemReg R;
	R.OP = FALSE;
	R.RT = A->shedule.b_RT;
	R.Object = A;

	Registration.push_back(R);
}

void CSheduler::EnsureOrder(ISheduled* Before, ISheduled* After)
{
	VERIFY(Before->shedule.b_RT && After->shedule.b_RT);

	for (u32 i = 0; i < ItemsRT.size(); i++)
	{
		if (ItemsRT[i].Object == After)
		{
			Item A = ItemsRT[i];
			ItemsRT.erase(ItemsRT.begin() + i);
			ItemsRT.push_back(A);
			return;
		}
	}
}

void CSheduler::Push(Item& I)
{
	Items.push_back(I);
	std::push_heap(Items.begin(), Items.end());
}

void CSheduler::Pop()
{
	std::pop_heap(Items.begin(), Items.end());
	Items.pop_back();
}

void CSheduler::ProcessStep()
{
	// Normal priority
	u32 dwTime = Device.dwTimeGlobal;
	CTimer eTimer;
	for (int i = 0; !Items.empty() && Top().dwTimeForExecute < dwTime; ++i)
	{
		u32 delta_ms = dwTime - Top().dwTimeForExecute;

		// Update
		Item T = Top();
#ifdef DEBUG_SCHEDULER
        Msg("SCHEDULER: process step [%s][%x][false]", *T.scheduled_name, T.Object);
#endif // DEBUG_SCHEDULER
		u32 Elapsed = dwTime - T.dwTimeOfLastExecute;
		bool condition;

		condition = (NULL == T.Object || !T.Object->shedule_Needed());
		if (condition)
		{
			// Erase element
#ifdef DEBUG_SCHEDULER
            Msg("SCHEDULER: process unregister [%s][%x][%s]", *T.scheduled_name, T.Object, "false");
#endif // DEBUG_SCHEDULER
			// if (T.Object)
			// Msg ("0x%08x UNREGISTERS because shedule_Needed() returned false",T.Object);
			// else
			// Msg ("UNREGISTERS unknown object");
			Pop();
			continue;
		}

		// Insert into priority Queue
		Pop();

		// Real update call
		// Msg ("------- %d:",Device.dwFrame);
#ifdef DEBUG
        T.Object->dbg_startframe = Device.dwFrame;
        eTimer.Start();
        // LPCSTR _obj_name = T.Object->shedule_Name().c_str();
#endif // DEBUG

		// Calc next update interval
		u32 dwMin = _max(u32(30), T.Object->shedule.t_min);
		u32 dwMax = (1000 + T.Object->shedule.t_max) / 2;
		float scale = T.Object->shedule_Scale();
		u32 dwUpdate = dwMin + iFloor(float(dwMax - dwMin) * scale);
		clamp(dwUpdate, u32(_max(dwMin, u32(20))), dwMax);


		static const bool s_probe_step = (Core.Params && strstr(Core.Params, "-parity-probe") != nullptr);
		bool const do_sample = s_probe_step && ((Device.dwFrame % 15u) == 0u);
		auto const st0 = do_sample ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
		char const* sample_name = do_sample ? T.scheduled_name.c_str() : nullptr;

		m_current_step_obj = T.Object;
		T.Object->shedule_Update(clampr(Elapsed, u32(1), u32(_max(u32(T.Object->shedule.t_max), u32(1000)))));
		if (do_sample)
		{
			double const dt_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - st0).count();
			g_shd_step_ms += dt_ms;
			accumulate_hot(g_shd_slots, g_shd_used, 16u, sample_name, dt_ms);
		}
		if (!m_current_step_obj)
		{
#ifdef DEBUG_SCHEDULER
            Msg("SCHEDULER: process unregister (self unregistering) [%s][%x][%s]", *T.scheduled_name, T.Object, "false");
#endif // DEBUG_SCHEDULER
			continue;
		}
		m_current_step_obj = NULL;

		// Fill item structure
		Item TNext;
		TNext.dwTimeForExecute = dwTime + dwUpdate;
		TNext.dwTimeOfLastExecute = dwTime;
		TNext.Object = T.Object;
		TNext.scheduled_name = T.Object->shedule_Name();
		ItemsProcessed.push_back(TNext);

		if (Device.dwPrecacheFrame == 0 && CPU::QPC() > cycles_limit)
		{
			// Only ratchet up the budget when items are genuinely overdue (> 30 ms),
			// preventing momentary multi-stalker convoys from locking the floor high.
			if (!Items.empty() && Top().dwTimeForExecute < dwTime && (dwTime - Top().dwTimeForExecute) > 30u)
				psShedulerTarget += (psShedulerReaction * 3);
			break;
		}
	}

	// Push "processed" back
	while (ItemsProcessed.size())
	{
		Push(ItemsProcessed.back());
		ItemsProcessed.pop_back();
	}

	// always try to decrease target
	psShedulerTarget -= psShedulerReaction;
}

/*
void CSheduler::Switch ()
{
if (fibered)
{
fibered = FALSE;
SwitchToFiber (fiber_main);
}
}
*/
void CSheduler::Update()
{
	R_ASSERT(Device.Statistic);
	// Initialize
	Device.Statistic->Sheduler.Begin();
	internal_Registration();
	g_bSheduleInProgress = TRUE;

#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: PROCESS STEP %d", Device.dwFrame);
#endif // DEBUG_SCHEDULER
	static const bool s_probe_upd = (Core.Params && strstr(Core.Params, "-parity-probe") != nullptr);
	bool const do_sample = s_probe_upd && ((Device.dwFrame % 15u) == 0u);
	double rt_ms = 0.0;
	if (do_sample)
	{
		g_shd_used = 0;
		g_shd_step_ms = 0.0;
		std::memset(g_r5_stk_ms, 0, sizeof(g_r5_stk_ms));
		g_lua_used = 0;
		g_r5_stk_count = 0;
	}
	g_r5_stk_sample = do_sample;

	// Realtime priority
	m_processing_now = true;
	u32 dwTime = Device.dwTimeGlobal;
	for (u32 it = 0; it < ItemsRT.size(); )
	{
		Item& T = ItemsRT[it];
		ISheduled* obj = T.Object;
		R_ASSERT(obj);
#ifdef DEBUG_SCHEDULER
        Msg("SCHEDULER: process step [%s][%x][true]", *obj->shedule_Name(), obj);
#endif // DEBUG_SCHEDULER
		if (!obj->shedule_Needed())
		{
#ifdef DEBUG_SCHEDULER
            Msg("SCHEDULER: process unregister [%s][%x][%s]", *obj->shedule_Name(), obj, "false");
#endif // DEBUG_SCHEDULER
			T.dwTimeOfLastExecute = dwTime;
			++it;
			continue;
		}

		u32 Elapsed = dwTime - T.dwTimeOfLastExecute;
#ifdef DEBUG
        VERIFY(obj->dbg_startframe != Device.dwFrame);
        obj->dbg_startframe = Device.dwFrame;
#endif
		auto const rt0 = do_sample ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
		char const* rname = do_sample ? obj->shedule_Name().c_str() : nullptr;
		obj->shedule_Update(Elapsed);
		if (do_sample)
		{
			double const d = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - rt0).count();
			rt_ms += d;
			accumulate_hot(g_shd_slots, g_shd_used, 16u, rname, d);
		}
		// obj may have unregistered itself during shedule_Update (erasing ItemsRT[it]).
		if (it < ItemsRT.size() && ItemsRT[it].Object == obj)
		{
			ItemsRT[it].dwTimeOfLastExecute = dwTime;
			++it;
		}
	}

	// Budget ProcessStep() independently of ItemsRT so realtime objects never starve AI ticks.
	cycles_start = CPU::QPC();
	cycles_limit = cycles_start + static_cast<u64>(static_cast<double>(CPU::qpc_freq) * static_cast<double>(psShedulerCurrent) * 1e-3);

	// Normal (sheduled)
	ProcessStep();
	m_processing_now = false;
	g_r5_stk_sample = false;
	if (do_sample)
	{
		std::sort(g_lua_slots, g_lua_slots + g_lua_used, [](LuaNameSlot const& a, LuaNameSlot const& b) { return a.ms > b.ms; });
		int lp = 0;
		g_r5_hot_lua[0] = '\0';
		for (u32 k = 0; k < g_lua_used && k < 6u && lp < static_cast<int>(sizeof(g_r5_hot_lua)) - 1; ++k)
			lp += std::snprintf(g_r5_hot_lua + lp, sizeof(g_r5_hot_lua) - lp, "%s%s:%s=%.2f(%u)", k ? " " : "", g_lua_slots[k].kind ? "A" : "E", g_lua_slots[k].name, g_lua_slots[k].ms, g_lua_slots[k].n);
		std::snprintf(g_r5_hot_stk, sizeof(g_r5_hot_stk),
			"n=%u vis=%.2f mem=%.2f inh=%.2f think=%.2f lua_look=%.2f inv=%.2f phys=%.2f touch=%.2f | binder=%.2f act_lua=%.2f eval_lua=%.2f",
			g_r5_stk_count, g_r5_stk_ms[0], g_r5_stk_ms[1], g_r5_stk_ms[2], g_r5_stk_ms[3], g_r5_stk_ms[4], g_r5_stk_ms[5], g_r5_stk_ms[6], g_r5_stk_ms[7], g_r5_stk_ms[8], g_r5_stk_ms[9], g_r5_stk_ms[10]);
		std::sort(g_shd_slots, g_shd_slots + g_shd_used, [](HotSlot const& a, HotSlot const& b) { return a.ms > b.ms; });
		int pos = std::snprintf(g_r5_hot_shd, sizeof(g_r5_hot_shd), "rt=%.2f step=%.2f", rt_ms, g_shd_step_ms);
		for (u32 k = 0; k < g_shd_used && k < 5u && pos > 0 && pos < static_cast<int>(sizeof(g_r5_hot_shd) - 1); ++k)
			pos += std::snprintf(g_r5_hot_shd + pos, sizeof(g_r5_hot_shd) - pos, " %s=%.2f(%u)", g_shd_slots[k].name, g_shd_slots[k].ms, g_shd_slots[k].count);
	}
#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: PROCESS STEP FINISHED %d", Device.dwFrame);
#endif // DEBUG_SCHEDULER
	clamp(psShedulerTarget, 1.2f, 33.f);
	psShedulerCurrent = 0.9f * psShedulerCurrent + 0.1f * psShedulerTarget;
	Device.Statistic->fShedulerLoad = psShedulerCurrent;

	// Finalize
	g_bSheduleInProgress = FALSE;
	internal_Registration();
	Device.Statistic->Sheduler.End();
}
