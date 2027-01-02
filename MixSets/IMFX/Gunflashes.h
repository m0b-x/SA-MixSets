/*
Credits for DK22Pac - IMFX
If you consider fixing something here, you should also consider fixing there: https://github.com/DK22Pac/imfx
*/

#pragma once
#include "plugin.h"
#include "game_sa\Fx_c.h"
#include "game_sa\CPed.h"
#include "game_sa\CTaskSimpleUseGun.h"
#include "GunflashLimits.h"
#include "WeaponData.h"
#include "WeaponFx.h"

class Gunflashes {
public:
	class PedExtension {
	public:
		// CTimer::m_FrameCounter of the last shot, 0 if its effects are already created
		unsigned int leftHandShotFrame = 0;
		unsigned int rightHandShotFrame = 0;

		// CTimer::m_snTimeInMilliseconds of the last smoke
		unsigned int leftHandSmokeTime = 0;
		unsigned int rightHandSmokeTime = 0;

		PedExtension(CPed*) {}
	};

	static plugin::PedExtendedData<PedExtension> pedExt;
	static bool bLeftHand;
	static inline bool installed = false; // Can only be undone by restarting the game
	static inline bool localParticleFix = false;
	static inline GunflashLimits limits;

	// Setup and configuration
	static void Setup(bool sampFix);
	static void AddDefaultWeaponData();
	static void UpdateWeaponData(unsigned int weaponID, const WeaponData& data);

	// Frame and effects processing
	static void ProcessPedRender(CPed* ped);
	static void CreateGunflashEffects(CPed* ped, bool leftHand, eWeaponType weaponType, FxSpace flashSpace);

	// Gunflash handling
	static bool __fastcall MyProcessUseGunTask(CTaskSimpleUseGun* task, int, CPed* ped);
	static bool __fastcall MyProcessUseGunTaskSAMP(CTaskSimpleUseGun* task, int, CPed* ped);
	static void __fastcall DoDriveByGunflash(CPed* driver, int, int, bool leftHand);
	static void __fastcall MyTriggerGunflash(Fx_c* fx, int, CEntity* owner, CVector& origin, CVector& target, bool doGunflash);
};
