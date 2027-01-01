#pragma once
#include "plugin.h"
#include "game_sa\CPed.h"

/*
	A thin trail of smoke from a hot barrel, after a long burst.

	Every hand that fires has a BarrelHeat. When it is hot and hasn't fired for a moment, small particles rise from the muzzle
	for some seconds and get wider and more transparent. The next shot ends it, the gun smoke takes over.
	They belong to "prt_sand", the white dust of wheels in the sand, or to "prt_smokeII_3_expand" if that one is missing.
	"cigarette_smoke" would fit better, but the texture of its thin part is almost empty.
	The game has both effects ready in g_fx (0xA9AE00, at 0x18 and 0x24), they get new particles with FxSystem_c::AddParticle
	(0x4AA440). Their look is an FxPrtMult_c (0x4AB290), its last value multiplies the life of the effect.

	Nothing is stored or done for peds that haven't fired, or while it is off.
*/
class BarrelSmoke {
public:
	static void Setup(bool enabled);

	// `muzzle` is relative to the bone, with the barrel along X. `amount` is the smoke of the weapon, see WeaponData
	static void OnShot(CPed* ped, int boneId, const RwV3d& muzzle, float amount);

	// Call while the ped is being rendered, after WeaponFx::FollowPed
	static void OnPedRender(CPed* ped);
};
