//---------------------------------------------------------------------------
#ifndef ParticleCustomH
#define ParticleCustomH

#include "../../Include/xrRender/ParticleCustom.h"
#include "FBasicVisual.h"

//---------------------------------------------------------------------------
class iParticleCustom : public iRender_Visual, public IParticleCustom
{
public:
	// geometry-format
	xray::render::common::GpuSlot gpu_particle;
public:
	virtual ~iParticleCustom() { ; }

	virtual IParticleCustom* dcast_ParticleCustom() { return this; }
};

//---------------------------------------------------------------------------
#endif //ParticleCustomH
