#ifndef _PURE_H_AAA_
#define _PURE_H_AAA_

// messages
#define REG_PRIORITY_LOW 0x11111111
#define REG_PRIORITY_NORMAL 0x22222222
#define REG_PRIORITY_HIGH 0x33333333
#define REG_PRIORITY_CAPTURE 0x7fffffff
#define REG_PRIORITY_INVALID static_cast<int>(0xffffffffu)

typedef void __fastcall RP_FUNC(void* obj);
#define DECLARE_MESSAGE_CL(name,calling) extern ENGINE_API RP_FUNC rp_##name; class ENGINE_API pure##name { public: virtual void calling On##name(void)=0; }

#define DECLARE_MESSAGE( name ) DECLARE_MESSAGE_CL(name, )
#define DECLARE_RP(name) void __fastcall rp_##name(void *p) { ((pure##name *)p)->On##name(); }

DECLARE_MESSAGE_CL(Frame, _BCL);

DECLARE_MESSAGE(Render);

DECLARE_MESSAGE(AppActivate);

DECLARE_MESSAGE(AppDeactivate);

DECLARE_MESSAGE(AppStart);

DECLARE_MESSAGE(AppEnd);

DECLARE_MESSAGE(DeviceReset);

DECLARE_MESSAGE(ScreenResolutionChanged);


//-----------------------------------------------------------------------------
struct _REG_INFO
{
	void* Object;
	int Prio;
	u32 Flags;
};

//ENGINE_API extern int __cdecl _REG_Compare(const void *, const void *);

template <class T>
class CRegistrator // the registrator itself
{
	// friend ENGINE_API int __cdecl _REG_Compare(const void *, const void *);
	static int __cdecl _REG_Compare(const void* e1, const void* e2)
	{
		const _REG_INFO* p1 = static_cast<const _REG_INFO*>(e1);
		const _REG_INFO* p2 = static_cast<const _REG_INFO*>(e2);
		if (p1->Prio == REG_PRIORITY_INVALID) return (p2->Prio == REG_PRIORITY_INVALID) ? 0 : 1;
		if (p2->Prio == REG_PRIORITY_INVALID) return -1;
		if (p2->Prio > p1->Prio) return 1;
		if (p2->Prio < p1->Prio) return -1;
		return 0;
	}

public:
	xr_vector<_REG_INFO> R;

	// constructor
	struct
	{
		u32 in_process : 1;
		u32 changed : 1;
	};

	CRegistrator()
	{
		in_process = false;
		changed = false;
	}

	//
	void Add(T* obj, int priority = REG_PRIORITY_NORMAL, u32 flags = 0)
	{
#ifdef DEBUG
        VERIFY(priority != REG_PRIORITY_INVALID);
        VERIFY(obj);
        for (u32 i = 0; i < R.size(); i++) VERIFY(!((R[i].Prio != REG_PRIORITY_INVALID) && (R[i].Object == (void*)obj)));
#endif
		_REG_INFO I;
		I.Object = obj;
		I.Prio = priority;
		I.Flags = flags;
		R.push_back(I);

		if (in_process) changed = true;
		else Resort();
	};

	void Remove(T* obj)
	{
		for (u32 i = 0; i < R.size(); i++)
		{
			if (R[i].Object == obj) R[i].Prio = REG_PRIORITY_INVALID;
		}
		if (in_process) changed = true;
		else Resort();
	};

	void Process(RP_FUNC* f)
	{
		in_process = true;
		if (R.empty())
		{
			in_process = false;
			return;
		}
		if (R[0].Prio == REG_PRIORITY_CAPTURE) f(R[0].Object);
		else
		{
			for (u32 i = 0; i < R.size(); i++)
				if (R[i].Prio != REG_PRIORITY_INVALID)
					f(R[i].Object);
		}
		if (changed) Resort();
		in_process = false;
	};

	void Resort(void)
	{
		qsort(&*R.begin(), R.size(), sizeof(_REG_INFO), _REG_Compare);
		while ((R.size()) && (R[R.size() - 1].Prio == REG_PRIORITY_INVALID)) R.pop_back();
		if (R.empty()) R.clear();
		changed = false;
	};
};

#endif
