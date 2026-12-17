#pragma once
#include "MosquitoBald.h"

class CZoneCampfire : public CMosquitoBald
{
private:
	typedef CMosquitoBald inherited;
protected:
	CParticlesObject* m_pEnablingParticles;
	CParticlesObject* m_pDisabledParticles;
	ref_sound m_disabled_sound;
	bool m_turned_on;
	bool m_spawning = false;
	u32 m_turn_time;

	virtual float GetIdleLightSmoothRate() const override { return 3.0f; }
	virtual bool HasExternalIdleLightScale() const override;
	virtual void PlayIdleParticles(bool bIdleLight = true);
	virtual void StopIdleParticles(bool bIdleLight = true);
	virtual BOOL AlwaysTheCrow();
	virtual void UpdateWorkload(u32 dt);

public:
	CZoneCampfire();
	virtual ~CZoneCampfire();
	BOOL net_Spawn(CSE_Abstract* DC) override;
	virtual void GoEnabledState();
	virtual void GoDisabledState();

	void turn_on_script();
	void turn_off_script();
	bool is_on();
	virtual void shedule_Update(u32 dt);
DECLARE_SCRIPT_REGISTER_FUNCTION
};
