/*
Credits for DK22Pac - IMFX
If you consider fixing something here, you should also consider fixing there: https://github.com/DK22Pac/imfx
*/

#pragma once
#include "plugin.h"
#include "game_sa\Fx_c.h"
#include "game_sa\CPed.h"
#include "game_sa\CTaskSimpleUseGun.h"
#include "GunflashConfig.h"

class Gunflashes {
public:
	class PedExtension {
	public:
		bool bLeftHandGunflashThisFrame = false;
		bool bRightHandGunflashThisFrame = false;
		unsigned int underflashEndTime = 0; // CTimer::m_snTimeInMilliseconds
		int underflashBone = 0;

		PedExtension(CPed*) {}

		void ClearShots() {
			bLeftHandGunflashThisFrame = false;
			bRightHandGunflashThisFrame = false;
		}
	};

	static plugin::PedExtendedData<PedExtension> pedExt;
	static bool bLeftHand;

	// Setup and configuration
	static void Setup(bool sampFix);
	static void AddDefaultWeaponData();
	static void UpdateWeaponData(unsigned int weaponID, const char* particle, bool rotate, bool smoke, bool underFlash);

	// Frame and effects processing
	static void ProcessPerFrame();
	static void ProcessPedRender(CPed* ped);
	static void CreateGunflashEffects(CPed* ped, bool leftHand);

	// Gunflash handling
	static bool __fastcall MyProcessUseGunTask(CTaskSimpleUseGun* task, int, CPed* ped);
	static bool __fastcall MyProcessUseGunTaskSAMP(CTaskSimpleUseGun* task, int, CPed* ped);
	static void __fastcall DoDriveByGunflash(CPed* driver, int, int, bool leftHand);
	static void __fastcall MyTriggerGunflash(Fx_c* fx, int, CEntity* owner, CVector& origin, CVector& target, bool doGunflash);

	//Underflash Handling
	static void DrawUnderflash(CPed* ped, int handBone);

	// Config Setters
	static void SetLocalParticleFix(bool value);
	static void SetGunflashLowerLight(bool value);
	static void SetUnderFlashLightRComponent(int r);
	static void SetUnderFlashLightGComponent(int g);
	static void SetUnderFlashLightBComponent(int b);
	static void SetUnderflashLightRange(float range);
	static void SetUnderflashShadowID(int id);
	static void SetUnderflashShadowIntensity(int intensity);
	static void SetUnderflashShadowRadius(float radius);
	static void SetUnderFlashShadowAngle(float angle);
	static void SetUnderflashOffsetX(float x);
	static void SetUnderflashOffsetY(float y);
	static void SetUnderflashOffsetZ(float z);
};
