//---------------------------------------------------------------------------
#ifndef particle_actionsH
#define particle_actionsH

#include <atomic>


namespace PAPI
{
	// refs
	struct ParticleEffect;

	struct PARTICLES_API ParticleAction
	{
		enum
		{
			ALLOW_ROTATE = (1 << 1)
		};

		Flags32 m_Flags;
		PActionEnum type; // Type field
		ParticleAction() { m_Flags.zero(); }

		virtual void Execute(ParticleEffect* pe, const float dt, float& m_max) = 0;
		virtual void Transform(const Fmatrix& m) = 0;

		virtual void Load(IReader& F) =0;
		virtual void Save(IWriter& F) =0;
	};

	DEFINE_VECTOR(ParticleAction*, PAVec, PAVecIt);

	class ParticleActions
	{
		PAVec actions;
		std::atomic<bool> m_bLocked{false};
	public:
		ParticleActions()
		{
			actions.reserve(4);
			m_bLocked.store(false, std::memory_order_relaxed);
		}

		~ParticleActions() { clear(); }
		IC void clear()
		{
			R_ASSERT(!m_bLocked.load(std::memory_order_acquire));
			for (PAVecIt it = actions.begin(); it != actions.end(); it++)
				xr_delete(*it);
			actions.clear();
		}

		IC void append(ParticleAction* pa)
		{
			R_ASSERT(!m_bLocked.load(std::memory_order_acquire));
			actions.push_back(pa);
		}

		IC bool empty() { return actions.empty(); }
		IC PAVecIt begin() { return actions.begin(); }
		IC PAVecIt end() { return actions.end(); }
		IC int size() { return actions.size(); }
		IC void resize(int cnt)
		{
			R_ASSERT(!m_bLocked.load(std::memory_order_acquire));
			actions.resize(cnt);
		}

		void copy(ParticleActions* src);

		void lock()
		{
			bool const was_locked = m_bLocked.exchange(true, std::memory_order_acq_rel);
			R_ASSERT(!was_locked);
		}

		void unlock()
		{
			bool const was_locked = m_bLocked.exchange(false, std::memory_order_acq_rel);
			R_ASSERT(was_locked);
		}
	};
};

//---------------------------------------------------------------------------
#endif
