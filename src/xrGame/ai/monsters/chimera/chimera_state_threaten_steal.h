#pragma once
#include "../state.h"

template <typename _Object>
class CStateChimeraThreatenSteal : public CStateMonsterMoveToPointEx<_Object>
{
	typedef CStateMonsterMoveToPointEx<_Object> inherited;

protected:
	using inherited::data;

public:
	IC CStateChimeraThreatenSteal(_Object* obj) : inherited(obj)
	{
	}

	virtual void initialize();
	virtual void finalize();
	virtual void execute();
	virtual bool check_completion();
	virtual bool check_start_conditions();
	DECLARE_CSTATE_BASE_MEMBERS(inherited)
};

#include "chimera_state_threaten_steal_inline.h"
