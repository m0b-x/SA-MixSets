/*
Credits for DK22Pac - IMFX
If you consider fixing something here, you should also consider fixing there: https://github.com/DK22Pac/imfx
*/

#include "Gunflashes.h"
#include "game_sa\FxManager_c.h"
#include "game_sa\common.h"
#include "game_sa\CWeaponInfo.h"
#include "game_sa\CGeneral.h"
#include "game_sa\CTimer.h"
#include "game_sa\CCamera.h"

#include "../MixSets.h"

#include "ePedBones.h"
#include "FxUpdateEvent.h"
#include "WeaponFx.h"
#include "MuzzleLight.h"
#include "BarrelSmoke.h"
#include "eWeaponType.h"
#include <algorithm>
#include <chrono>
using namespace plugin;

// Constants
const char* const DEFAULT_GUNFLASH_FX = "gunflash";
const char* const DEFAULT_GUNSMOKE_FX = "gunsmoke";
// Smoke doesn't look good when shooting from a vehicle which is faster than this
const float MAX_VEHICLE_SPEED_FOR_SMOKE = 0.15f;
// Distance to the camera. Further effects are only a few pixels, but cost the same
const float MAX_FLASH_DISTANCE = 100.0f;
const float MAX_SMOKE_DISTANCE = 40.0f;
const int weaponArraySize = WEAPONTYPE_MINIGUN + 1;

// Gunflashes
bool Gunflashes::bLeftHand = false;

PedExtendedData<Gunflashes::PedExtension> Gunflashes::pedExt;

// Weapon data structure
WeaponData weaponArray[weaponArraySize];
inline static WeaponData const defaultWeaponDataObj;

void Gunflashes::AddDefaultWeaponData()
{
	for (int weaponID = WEAPONTYPE_PISTOL; weaponID <= WEAPONTYPE_SNIPERRIFLE; ++weaponID) {
		weaponArray[weaponID] = WeaponData();
	}
	weaponArray[WEAPONTYPE_MINIGUN] = WeaponData();
}


void Gunflashes::UpdateWeaponData(unsigned int weaponID, const WeaponData& data)
{
	if (weaponID < weaponArraySize)
	{
		weaponArray[weaponID] = data;
	}
}


static void MeasureFrame()
{
	// Not CTimer, its time is scaled and clipped
	using Clock = std::chrono::steady_clock;
	static Clock::time_point last = Clock::now();
	const Clock::time_point now = Clock::now();
	Gunflashes::limits.OnFrame(std::chrono::duration<float, std::milli>(now - last).count());
	last = now;
}

void Gunflashes::Setup(bool sampFix)
{
	installed = true;

	patch::SetUChar(0x741353, 0); // Add gunflash for cuntgun

	patch::Nop(0x73306D, 9); // Remove default gunflashes (brightHand = 0)
	patch::Nop(0x7330FF, 9); // Remove default gunflashes (bRightHand = 1)
	patch::SetUShort(0x5DF425, 0xE990); // Remove default gunflashes 

	patch::RedirectCall(0x742299, DoDriveByGunflash);
	patch::RedirectJump(0x4A0DE0, MyTriggerGunflash);

	patch::SetPointer(0x86D744, (sampFix) ? MyProcessUseGunTaskSAMP : MyProcessUseGunTask);

	AddDefaultWeaponData();

	WeaponFx::Setup();
	MuzzleLight::Setup();
	fxUpdateEvent.before += MeasureFrame;
	Events::pedRenderEvent.before += ProcessPedRender;
}

static const WeaponData& GetWeaponData(unsigned int weaponID)
{
	return weaponID < weaponArraySize ? weaponArray[weaponID] : defaultWeaponDataObj;
}

struct Muzzle {
	int boneId;
	RwV3d offset; // Relative to the bone, the barrel is along X
};

static Muzzle GetMuzzle(CPed* ped, bool leftHand)
{
	const auto weaponType = ped->GetWeapon()->m_eWeaponType;
	const RwV3d offset = CWeaponInfo::GetWeaponInfo(weaponType, ped->GetWeaponSkill(weaponType))->m_vecFireOffset;
	if (!leftHand)
		return { BONE_RIGHTWRIST, offset };

	// Same as CVisibilityPlugins::RenderWeaponPedsForPC places the second weapon:
	// moved by (0.04, -0.05, 0.0), then rotated by 180 degrees around X
	return { BONE_LEFTWRIST, { offset.x + 0.04f, 0.05f - offset.y, -offset.z } };
}

// Doesn't compare the weapon info like MyProcessUseGunTask. It differs for SA-MP players
// with another weapon skill than the local player, they would shoot without a gunflash
bool __fastcall Gunflashes::MyProcessUseGunTaskSAMP(CTaskSimpleUseGun* task, int, CPed* ped)
{
	if (task->bRightHand) {
		bLeftHand = false;
		CallMethod<0x61EB10>(task, ped, false);
	}
	if (task->bLefttHand) {
		bLeftHand = true;
		CallMethod<0x61EB10>(task, ped, true);
		bLeftHand = false;
	}
	task->bRightHand = false;
	task->bLefttHand = false;
	return 0;
}

bool __fastcall Gunflashes::MyProcessUseGunTask(CTaskSimpleUseGun* task, int, CPed* ped)
{
	if (task->m_pWeaponInfo == CWeaponInfo::GetWeaponInfo(ped->GetWeapon()->m_eWeaponType, ped->GetWeaponSkill()))
	{
		if (task->bRightHand) {
			bLeftHand = false;

			CallMethod<0x61EB10>(task, ped, false);
		}
		if (task->bLefttHand) {
			bLeftHand = true;
			CallMethod<0x61EB10>(task, ped, true);
			bLeftHand = false;
		}
		task->bRightHand = false;
		task->bLefttHand = false;
	}
	return 0;
}

void __fastcall Gunflashes::DoDriveByGunflash(CPed* driver, int, int, bool leftHand) {
	bLeftHand = leftHand;
	CVector origin(0.0f, 0.0f, 0.0f);
	CVector target(0.0f, 0.0f, 0.0f);
	MyTriggerGunflash(&g_fx, 0, driver, origin, target, true);
}

// For everything that isn't a ped: vehicles with guns, and scripts which create gunflashes without a shooter
static bool AllowSmokeOf(const CEntity* shooter) {
	static const CEntity* lastShooter = nullptr; // Only for comparison, might be deleted already
	static unsigned int lastSmokeTime = 0;

	if (!shooter || shooter != lastShooter) {
		lastShooter = shooter;
		lastSmokeTime = CTimer::m_snTimeInMilliseconds;
		return true;
	}
	return Gunflashes::limits.AllowSmoke(lastSmokeTime, CTimer::m_snTimeInMilliseconds);
}

void __fastcall Gunflashes::MyTriggerGunflash(Fx_c* fx, int, CEntity* entity, CVector& origin, CVector& target, bool doGunflash) {
	if (entity && entity->m_nType == ENTITY_TYPE_PED) {
		CPed* owner = reinterpret_cast<CPed*>(entity);

		auto& pedExtData = pedExt.Get(owner);
		// Both hands can fire in the same frame, don't clear the other one
		(bLeftHand ? pedExtData.leftHandShotFrame : pedExtData.rightHandShotFrame) = CTimer::m_FrameCounter;

		const WeaponData& weapon = GetWeaponData(owner->GetWeapon()->m_eWeaponType);
		const Muzzle muzzle = GetMuzzle(owner, bLeftHand);
		MuzzleLight::OnShot(owner, muzzle.boneId, muzzle.offset, weapon.underFlash);
		BarrelSmoke::OnShot(owner, muzzle.boneId, muzzle.offset, weapon.smoke);
	}
	else {

		if (CVector::Distance(target, origin) > 0.0f) {
			RwMatrix fxMat;
			fx->CreateMatFromVec(&fxMat, &origin, &target);
			RwV3d offset = { 0.0f, 0.0f, 0.0f };
			FxSystem_c* gunflashFx = g_fxMan.CreateFxSystem(const_cast<char*>(DEFAULT_GUNFLASH_FX), &offset, &fxMat, false);
			if (gunflashFx) {
				if (MixSets::G_GunflashEmissionMult > -1.0f) gunflashFx->SetRateMult(MixSets::G_GunflashEmissionMult);
				gunflashFx->CopyParentMatrix();
				gunflashFx->PlayAndKill();
			}
			FxSystem_c* smokeFx = AllowSmokeOf(entity)
				? g_fxMan.CreateFxSystem(const_cast<char*>(DEFAULT_GUNSMOKE_FX), &offset, &fxMat, false) : nullptr;
			if (smokeFx) {
				smokeFx->CopyParentMatrix();
				smokeFx->PlayAndKill();
			}
		}
	}
	bLeftHand = false;
}

void Gunflashes::CreateGunflashEffects(CPed* ped, bool leftHand) {
	const float distance = CVector::Distance(ped->GetPosition(), TheCamera.GetPosition());
	if (distance > MAX_FLASH_DISTANCE)
		return;

	const WeaponData& weapon = GetWeaponData(ped->GetWeapon()->m_eWeaponType);
	const Muzzle muzzle = GetMuzzle(ped, leftHand);

	const FxSpace flashSpace = localParticleFix ? FxSpace::Local : FxSpace::Carried;
	WeaponFx::Spawn(ped, muzzle.boneId, weapon.particleName, muzzle.offset, flashSpace, weapon.rotate, MixSets::G_GunflashEmissionMult,
		limits.GetFlashScale(distance));

	// m_pVehicle is still set after the ped has left it
	const bool inFastVehicle = ped->bInVehicle && ped->m_pVehicle
		&& ped->m_pVehicle->m_vecMoveSpeed.Magnitude() >= MAX_VEHICLE_SPEED_FOR_SMOKE;
	auto& pedExtData = pedExt.Get(ped);
	unsigned int& lastSmokeTime = leftHand ? pedExtData.leftHandSmokeTime : pedExtData.rightHandSmokeTime;
	if (weapon.smoke > 0.0f && !inFastVehicle && distance < MAX_SMOKE_DISTANCE
		&& limits.AllowSmoke(lastSmokeTime, CTimer::m_snTimeInMilliseconds)) {
		// The emitters create one or two particles, a multiplier for them would be too coarse: double is two effects, half is half as opaque
		for (float amount = weapon.smoke; amount > 0.0f; amount -= 1.0f)
			WeaponFx::Spawn(ped, muzzle.boneId, DEFAULT_GUNSMOKE_FX, muzzle.offset, FxSpace::World, false, -1.0f, 1.0f, (std::min)(amount, 1.0f));
	}
}

void Gunflashes::ProcessPedRender(CPed* ped) {
	WeaponFx::FollowPed(ped);
	BarrelSmoke::OnPedRender(ped);

	auto& pedExtData = pedExt.Get(ped);
	const bool leftHandFired = pedExtData.leftHandShotFrame == CTimer::m_FrameCounter;
	const bool rightHandFired = pedExtData.rightHandShotFrame == CTimer::m_FrameCounter;
	// Peds are rendered more than once per frame if there is a mirror
	pedExtData.leftHandShotFrame = pedExtData.rightHandShotFrame = 0;

	if (leftHandFired) CreateGunflashEffects(ped, true);
	if (rightHandFired) CreateGunflashEffects(ped, false);
}
