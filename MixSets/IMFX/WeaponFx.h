#pragma once
#include "plugin.h"
#include "game_sa\CPed.h"
#include "game_sa\FxSystem_c.h"

/*
	Effects that stay on a ped's weapon, at any frame rate.

	Order of a game frame, which is why this exists:
	  1. CWorld::Process   peds and vehicles move, weapons fire
	  2. g_fx.Update       existing particles age, playing effects emit
	  3. PreRender         hand bones get their pose for this frame
	  4. ped render        effects are spawned here, the only place with the final bone pose
	  5. g_fx.Render

	An effect that is only created in 4 emits in 2 of the next frame, using a pose that is already
	one frame old. So here an effect:
	  - emits its first particles right when it is spawned (4), and is visible in the same frame;
	  - is moved along with the ped or its vehicle before the game updates it (2);
	  - is put on the exact bone pose every time the ped is rendered (4).
*/
enum class FxSpace {
	Local,   // Engine's local particles. They can't draw FX_INFO_TRAIL / FX_INFO_DIR, see WeaponFx::Spawn
	Carried, // World space particles which are moved rigidly together with the weapon
	World    // Emitted at the weapon, then left behind (smoke)
};

class WeaponFx {
public:
	static void Setup();

	// Bone matrix of the current frame. Only final after PreRender. nullptr if the model doesn't have it
	static RwMatrix* GetBoneMatrix(CPed* ped, int boneId);

	// `offset` is relative to the bone. Has to be called while the ped is being rendered, or from afterPreRenderEvent.
	// `Local` becomes `Carried` for effects which the engine can't draw with local particles.
	// `particleShare` (0-1) reduces the particles, but keeps at least one of each emitter that would have any.
	// `opacity` (0-1) is the one of each particle.
	static void Spawn(CPed* ped, int boneId, const char* fxName, const RwV3d& offset, FxSpace space, bool randomRoll, float rateMult,
		float particleShare = 1.0f, float opacity = 1.0f);

	// Puts all effects of the ped on the current bone pose. Call when the ped is rendered, before Spawn
	static void FollowPed(CPed* ped);

	// Moves the existing particles of the effect rigidly, as if they were attached to something that went `from` -> `to`.
	// Returns how many it has
	static unsigned int MoveParticles(FxSystem_c* fx, const RwMatrix& from, const RwMatrix& to);
};
