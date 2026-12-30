#ifndef	FactoryPtr_included
#define FactoryPtr_included
#pragma once

#include "RenderFactory.h"
#include "../../Include/xrAPI/xrAPI.h"

extern IRenderFactory* xrRender_DefaultFactory();

#define FACTORY_PTR_INSTANCIATE(Class) \
	template<> \
	inline void FactoryPtr<I##Class>::CreateObjectWith(IRenderFactory* factory) \
{ \
	R_ASSERT2(factory != NULL, "FactoryPtr accessed before renderer backend selection"); \
	m_pFactory = factory; \
	m_pObject = factory->Create##Class(); \
} \
	template<> \
	inline void FactoryPtr<I##Class>::DestroyObject(void) \
{ \
	if (!m_pObject) return; \
	IRenderFactory* f = m_pFactory ? m_pFactory : RenderFactory; \
	R_ASSERT2(f != NULL, "FactoryPtr destroyed without an owning render factory"); \
	f->Destroy##Class(m_pObject); \
	m_pObject = NULL; \
	m_pFactory = NULL; \
}


template <class T>
class FactoryPtr
{
public:
	FactoryPtr() : m_pObject(NULL), m_pFactory(NULL)
	{
		if (IRenderFactory* f = ActiveFactory())
			CreateObjectWith(f);
	}
	~FactoryPtr() { DestroyObject(); }

	FactoryPtr(const FactoryPtr<T>& _in) : m_pObject(NULL), m_pFactory(NULL)
	{
		if (_in.m_pObject != NULL)
		{
			IRenderFactory* f = ActiveFactory();
			if (!f)
				f = _in.m_pFactory;
			CreateObjectWith(f);
			m_pObject->Copy(*_in.m_pObject);
		}
	}

	FactoryPtr& operator=(const FactoryPtr& _in)
	{
		if (this == &_in)
			return *this;
		if (_in.m_pObject != NULL)
		{
			EnsureCreated();
			m_pObject->Copy(*_in.m_pObject);
		}
		else if (m_pObject != NULL)
		{
			DestroyObject();
		}
		return *this;
	}

	T& operator*() const
	{
		EnsureCreated();
		return *m_pObject;
	}
	T* operator->() const
	{
		EnsureCreated();
		return m_pObject;
	}

	IRenderFactory* owner_factory() const { return m_pFactory; }

	// unspecified bool type
	typedef T const* (FactoryPtr::*unspecified_bool_type)() const;
	operator unspecified_bool_type() const { return (!m_pObject ? 0 : &FactoryPtr::get); }
	bool operator!() const { return m_pObject == 0; }

private:
	static IRenderFactory* ActiveFactory()
	{
		if (RenderFactory)
			return RenderFactory;
		if (IRenderFactory* def = xrRender_DefaultFactory())
		{
			RenderFactory = def;
			return def;
		}
		return NULL;
	}

	void EnsureCreated() const
	{
		if (!m_pObject)
		{
			IRenderFactory* f = ActiveFactory();
			R_ASSERT2(f != NULL, "FactoryPtr accessed before renderer backend selection");
			const_cast<FactoryPtr<T>*>(this)->CreateObjectWith(f);
		}
	}

	void CreateObjectWith(IRenderFactory* factory);
	void DestroyObject();
	T const* get() const { return m_pObject; }
private:
	mutable T* m_pObject;
	mutable IRenderFactory* m_pFactory;
};


#ifndef _EDITOR
FACTORY_PTR_INSTANCIATE(UISequenceVideoItem)
FACTORY_PTR_INSTANCIATE(UIShader)
FACTORY_PTR_INSTANCIATE(StatGraphRender)
FACTORY_PTR_INSTANCIATE(ConsoleRender)
FACTORY_PTR_INSTANCIATE(RenderDeviceRender)
#	ifdef DEBUG
		FACTORY_PTR_INSTANCIATE(ObjectSpaceRender)
#	endif // DEBUG
FACTORY_PTR_INSTANCIATE(ApplicationRender)
FACTORY_PTR_INSTANCIATE(WallMarkArray)
FACTORY_PTR_INSTANCIATE(StatsRender);
#endif // _EDITOR

#ifndef _EDITOR
FACTORY_PTR_INSTANCIATE(FlareRender)
FACTORY_PTR_INSTANCIATE(ThunderboltRender)
FACTORY_PTR_INSTANCIATE(ThunderboltDescRender)
FACTORY_PTR_INSTANCIATE(LensFlareRender)
FACTORY_PTR_INSTANCIATE(ImGuiRender)
FACTORY_PTR_INSTANCIATE(RainRender)
FACTORY_PTR_INSTANCIATE(EnvironmentRender)
FACTORY_PTR_INSTANCIATE(EnvDescriptorRender)
FACTORY_PTR_INSTANCIATE(EnvDescriptorMixerRender)
#endif // _EDITOR
FACTORY_PTR_INSTANCIATE(FontRender)


#endif	//	FactoryPtr_included
