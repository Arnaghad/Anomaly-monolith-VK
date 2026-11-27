#pragma once

#include "../state.h"


template <typename _Object>
class CStateMonsterFindEnemy : public CState<_Object>
{
protected:
	typedef CState<_Object> inherited;
	typedef CState<_Object>* state_ptr;

public:
	CStateMonsterFindEnemy(_Object* obj);
	virtual ~CStateMonsterFindEnemy();
	virtual void remove_links(CObject* object) { inherited::remove_links(object); }

	virtual void reselect_state();
	DECLARE_CSTATE_BASE_MEMBERS(inherited)
};

#include "monster_state_find_enemy_inline.h"
