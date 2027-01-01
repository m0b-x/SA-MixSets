#include "WeaponFx.h"
#include "FxUpdateEvent.h"
#include "RigidPose.h"
#include "game_sa\common.h"
#include "game_sa\CCamera.h"
#include "game_sa\CGeneral.h"
#include "game_sa\CTimer.h"
#include "game_sa\CVehicle.h"
#include "game_sa\FxEmitterBP_c.h"
#include "game_sa\FxManager_c.h"
#include <algorithm>
#include <vector>

using namespace plugin;

namespace {
	// The SDK only forward declares it
	struct FxParticle {
		void* links[2];
		float totalLife;
		float currentLife;
		RwV3d pos;
		RwV3d velocity;
		FxSystem_c* system;
		unsigned char red, green, blue, alpha; // Multipliers, 255 = the color of the effect
	};
	VALIDATE_OFFSET(FxParticle, pos, 0x10);
	VALIDATE_OFFSET(FxParticle, velocity, 0x1C);
	VALIDATE_OFFSET(FxParticle, system, 0x28);
	VALIDATE_OFFSET(FxParticle, alpha, 0x2F);

	struct FxEmitter {
		void* vtable;
		void* blueprint;
		FxSystem_c* system;
		bool enabled;
		float pendingParticles; // Created once it reaches 1, the fraction is kept for the next update
	};
	VALIDATE_OFFSET(FxEmitter, pendingParticles, 0x10);

	struct FxInfo {
		void* vtable;
		unsigned short type;
	};
	constexpr unsigned short FX_INFO_TRAIL = 0x4010;
	constexpr unsigned short FX_INFO_DIR = 0x4040;

	struct AttachedFx {
		FxSystem_c* fx;
		CPed* ped;
		int boneId;
		FxSpace space;
		float opacity;           // Of its new particles
		const CEntity* carrier;  // Only for comparison, might be deleted already
		RwMatrix poseInCarrier;  // Bone pose relative to the carrier, as of the last render
		bool alive;              // Only used in AfterFxUpdate
	};

	std::vector<AttachedFx> attachedFxs;

	// The thing that moves the weapon through the world
	CEntity* GetCarrier(CPed* ped) {
		if (ped->bInVehicle && ped->m_pVehicle)
			return ped->m_pVehicle;
		return ped;
	}

	struct PoseChange {
		const RwMatrix* from;
		const RwMatrix* to;
	};

	void MoveParticleCB(Particle_c* particle, int, void** data) {
		auto* prt = reinterpret_cast<FxParticle*>(particle);
		const auto* change = static_cast<const PoseChange*>(*data);
		rigid::Store(prt->pos, rigid::PointToWorld(*change->to, rigid::PointToLocal(*change->from, prt->pos)));
		rigid::Store(prt->velocity, rigid::DirToWorld(*change->to, rigid::DirToLocal(*change->from, prt->velocity)));
	}

	// Only changes new particles, so it can be called as often as needed
	void SetOpacity(FxParticle* particle, float opacity) {
		if (particle->alpha == 255)
			particle->alpha = static_cast<unsigned char>(opacity * 254.0f);
	}

	void SetOpacityCB(Particle_c* particle, int, void** data) {
		SetOpacity(reinterpret_cast<FxParticle*>(particle), *static_cast<const float*>(*data));
	}

	// All effects with the same blueprint share one list of particles, so ForAllParticles would go through it for each effect.
	// attachedFxs has to be sorted
	void ApplyOpacities() {
		static std::vector<const FxSystemBP_c*> blueprints;
		blueprints.clear();
		for (const auto& attached : attachedFxs) {
			const auto* blueprint = static_cast<const FxSystemBP_c*>(attached.fx->m_pBlueprint);
			if (attached.opacity < 1.0f && std::ranges::find(blueprints, blueprint) == blueprints.end())
				blueprints.push_back(blueprint);
		}

		for (const auto* blueprint : blueprints) {
			for (int i = 0; i < blueprint->m_nNumEmitters; i++) {
				auto* emitter = static_cast<FxEmitterBP_c*>(blueprint->m_emittersList[i]);
				if (emitter->field_4 != 0)
					continue; // The type. Only this one has particles, ForAllParticles checks it too
				auto& particles = emitter->m_emitterPrts;
				for (ListItem_c* it = particles.GetHead(); it; it = particles.GetNext(it)) {
					auto* particle = reinterpret_cast<FxParticle*>(it);
					if (particle->alpha != 255)
						continue; // Done before
					const auto found = std::ranges::lower_bound(attachedFxs, particle->system, {}, &AttachedFx::fx);
					if (found != attachedFxs.end() && found->fx == particle->system && found->opacity < 1.0f)
						SetOpacity(particle, found->opacity);
				}
			}
		}
	}

	void MoveTo(AttachedFx& attached, const RwMatrix& pose) {
		FxSystem_c* fx = attached.fx;
		if (attached.space == FxSpace::Carried)
			WeaponFx::MoveParticles(fx, *fx->m_pParentMatrix, pose);
		fx->SetMatrix(const_cast<RwMatrix*>(&pose)); // Copies, the effect owns its parent matrix
		RwMatrixUpdate(fx->m_pParentMatrix);
	}

	void RememberPose(AttachedFx& attached, const RwMatrix& bone) {
		CEntity* carrier = GetCarrier(attached.ped);
		attached.carrier = carrier;
		attached.poseInCarrier = bone;
		rigid::PoseToLocal(attached.poseInCarrier, bone, carrier->GetMatrix());
	}

	// Entities have moved, but bones are still the ones of the last frame
	void BeforeFxUpdate() {
		for (auto& attached : attachedFxs) {
			CEntity* carrier = GetCarrier(attached.ped);
			if (carrier != attached.carrier)
				continue; // Entered or left a vehicle, wait for the next bone pose

			RwMatrix pose = attached.poseInCarrier;
			rigid::PoseToWorld(pose, attached.poseInCarrier, carrier->GetMatrix());
			MoveTo(attached, pose);
		}
	}

	// The game destroys finished effects during the update, nothing could reuse their memory yet
	void AfterFxUpdate() {
		if (attachedFxs.empty())
			return;

		// Sorted, to go only once through the list of all effects in the game
		std::ranges::sort(attachedFxs, {}, &AttachedFx::fx);
		for (auto& attached : attachedFxs)
			attached.alive = false;

		auto& list = g_fxMan.m_fxSystemList;
		for (FxSystem_c* it = list.GetHead(); it; it = list.GetNext(it)) {
			const auto found = std::ranges::lower_bound(attachedFxs, it, {}, &AttachedFx::fx);
			if (found != attachedFxs.end() && found->fx == it)
				found->alive = true;
		}

		std::erase_if(attachedFxs, [](const AttachedFx& attached) { return !attached.alive; });
		ApplyOpacities();
		// Left behind particles don't need the weapon once the emission is over
		std::erase_if(attachedFxs, [](const AttachedFx& attached) { return attached.space == FxSpace::World && attached.fx->m_nPlayStatus != FX_PLAYING; });
	}

	void DetachPed(CPed* ped) {
		std::erase_if(attachedFxs, [ped](const AttachedFx& attached) { return attached.ped == ped; });
	}

	// The engine draws trails and directional sprites straight from particle's position and velocity,
	// without transforming them if the particle is local
	bool NeedsWorldSpace(const FxSystem_c* fx) {
		const auto* blueprint = static_cast<const FxSystemBP_c*>(fx->m_pBlueprint);
		for (int i = 0; i < blueprint->m_nNumEmitters; i++) {
			const auto& infos = static_cast<const FxEmitterBP_c*>(blueprint->m_emittersList[i])->m_fxInfoManager;
			for (unsigned int j = 0; j < infos.m_nNumInfos; j++) {
				const unsigned short type = static_cast<FxInfo* const*>(infos.m_pInfos)[j]->type;
				if (type == FX_INFO_TRAIL || type == FX_INFO_DIR)
					return true;
			}
		}
		return false;
	}

	// Only lowering the rate would remove the emitters which create a single particle, usually the glow.
	// n >= 1 particles become n * share + (1 - share), which is still >= 1
	void ReduceParticles(FxSystem_c* fx, float share) {
		fx->SetRateMult(fx->m_nRateMult / 1000.0f * share);
		const int numEmitters = static_cast<const FxSystemBP_c*>(fx->m_pBlueprint)->m_nNumEmitters;
		for (int i = 0; i < numEmitters; i++)
			static_cast<FxEmitter*>(fx->m_pPrimsPtrList[i])->pendingParticles = 1.0f - share;
	}
}

void WeaponFx::Setup() {
	fxUpdateEvent.before += BeforeFxUpdate;
	fxUpdateEvent.after += AfterFxUpdate;
	Events::pedDtorEvent.before += DetachPed;
	Events::restartGameEvent.before += [] { attachedFxs.clear(); }; // Destroys all effects outside of the update
}

unsigned int WeaponFx::MoveParticles(FxSystem_c* fx, const RwMatrix& from, const RwMatrix& to) {
	PoseChange change = { &from, &to };
	return fx->ForAllParticles(MoveParticleCB, &change);
}

RwMatrix* WeaponFx::GetBoneMatrix(CPed* ped, int boneId) {
	if (!ped->m_pRwObject || ped->m_pRwObject->type != rpCLUMP)
		return nullptr;

	RpHAnimHierarchy* hierarchy = GetAnimHierarchyFromSkinClump(ped->m_pRwClump);
	if (!hierarchy)
		return nullptr;

	const int index = RpHAnimIDGetIndex(hierarchy, boneId);
	return index >= 0 ? &RpHAnimHierarchyGetMatrixArray(hierarchy)[index] : nullptr;
}

void WeaponFx::Spawn(CPed* ped, int boneId, const char* fxName, const RwV3d& offset, FxSpace space, bool randomRoll, float rateMult, float particleShare, float opacity) {
	RwMatrix* bone = GetBoneMatrix(ped, boneId);
	if (!bone)
		return;

	// Neither the name nor the position are modified by the game
	RwV3d position = offset;
	FxSystem_c* fx = g_fxMan.CreateFxSystem(const_cast<char*>(fxName), &position, bone, true);
	if (!fx)
		return;

	// Bones are freed together with the ped's model, which can happen while the effect is still playing
	fx->CopyParentMatrix();
	RwMatrixUpdate(fx->m_pParentMatrix);

	// Effects shoot along Y, weapons along X
	static RwV3d axisY = { 0.0f, 1.0f, 0.0f };
	static RwV3d axisZ = { 0.0f, 0.0f, 1.0f };
	RwMatrixRotate(&fx->m_localMatrix, &axisZ, -90.0f, rwCOMBINEPRECONCAT);
	if (randomRoll)
		RwMatrixRotate(&fx->m_localMatrix, &axisY, CGeneral::GetRandomNumberInRange(0.0f, 360.0f), rwCOMBINEPRECONCAT);

	if (rateMult > -1.0f)
		fx->SetRateMult(rateMult);

	if (space == FxSpace::Local && NeedsWorldSpace(fx))
		space = FxSpace::Carried;
	fx->SetLocalParticles(space == FxSpace::Local);

	fx->PlayAndKill();
	if (particleShare < 1.0f)
		ReduceParticles(fx, particleShare); // After PlayAndKill, which resets the emitters
	fx->Update(TheCamera.m_pRwCamera, CTimer::ms_fTimeStep * 0.02f); // Same time step as the game uses

	auto& attached = attachedFxs.emplace_back(AttachedFx{ fx, ped, boneId, space, opacity });
	RememberPose(attached, *bone);
	if (opacity < 1.0f)
		fx->ForAllParticles(SetOpacityCB, &opacity);
}

void WeaponFx::FollowPed(CPed* ped) {
	for (auto& attached : attachedFxs) {
		if (attached.ped != ped)
			continue;
		if (const RwMatrix* bone = GetBoneMatrix(ped, attached.boneId)) {
			MoveTo(attached, *bone);
			RememberPose(attached, *bone);
		}
	}
}
