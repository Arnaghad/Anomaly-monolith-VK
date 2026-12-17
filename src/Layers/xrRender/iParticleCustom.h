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
#ifndef XRAY_NATIVE_R5
	ref_geom geom;
#endif
public:
	virtual ~iParticleCustom() { ; }

	virtual IParticleCustom* dcast_ParticleCustom() { return this; }
};

//---------------------------------------------------------------------------
#endif //ParticleCustomH
