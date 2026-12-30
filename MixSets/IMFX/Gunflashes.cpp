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

#include "../MixSets.h"

/*
#include <Windows.h>
#include <shlobj.h>
*/
/*
#include <CAnimManager.h>
#include <CAnimBlendAssociation.h>
#include <CAnimBlendHierarchy.h>
#include <CAnimBlock.h>
#include <CAnimBlendAssocGroup.h>
*/
#include "ePedBones.h"
#include "IMFX\GunflashConfig.h"
#include <IMFX\WeaponData.h>
#include "WeaponFx.h"
#include "RigidPose.h"
#include "CShadows.h"
#include <CPointLights.h>
#include "eWeaponType.h"
using namespace plugin;

// Constants
// How long the underflash is lit after a shot, one frame at 30 fps
const unsigned int UNDERFLASH_DURATION_MS = 33;
// Smoke doesn't look good when shooting from a vehicle which is faster than this
const float MAX_VEHICLE_SPEED_FOR_SMOKE = 0.15f;
const int weaponArraySize = WEAPONTYPE_MINIGUN + 1;

// Gunflashes
bool Gunflashes::bLeftHand = false;
static GunflashConfig g_gunflashConfig;


PedExtendedData<Gunflashes::PedExtension> Gunflashes::pedExt;

// Weapon data structure
WeaponData weaponArray[weaponArraySize];
inline static WeaponData const defaultWeaponDataObj;

// Config Setters
void Gunflashes::SetLocalParticleFix(bool value) { g_gunflashConfig.setLocalParticleFix(value); }
void Gunflashes::SetGunflashLowerLight(bool value) { g_gunflashConfig.setGunflashLowerLight(value); }
void Gunflashes::SetUnderFlashLightRComponent(int r) { g_gunflashConfig.setUnderflashColor(r, g_gunflashConfig.getUnderflashColor().g, g_gunflashConfig.getUnderflashColor().b); }
void Gunflashes::SetUnderFlashLightGComponent(int g) { g_gunflashConfig.setUnderflashColor(g_gunflashConfig.getUnderflashColor().r, g, g_gunflashConfig.getUnderflashColor().b); }
void Gunflashes::SetUnderFlashLightBComponent(int b) { g_gunflashConfig.setUnderflashColor(g_gunflashConfig.getUnderflashColor().r, g_gunflashConfig.getUnderflashColor().g, b); }
void Gunflashes::SetUnderflashLightRange(float range) { g_gunflashConfig.setUnderflashLightRange(range); }
void Gunflashes::SetUnderflashShadowID(int id) { g_gunflashConfig.setUnderflashShadow(id, g_gunflashConfig.getUnderflashShadowIntensity(), g_gunflashConfig.getUnderflashShadowRadius(), g_gunflashConfig.getUnderflashShadowAngle()); }
void Gunflashes::SetUnderflashShadowIntensity(int intensity) { g_gunflashConfig.setUnderflashShadow(g_gunflashConfig.getUnderflashShadowID(), intensity, g_gunflashConfig.getUnderflashShadowRadius(), g_gunflashConfig.getUnderflashShadowAngle()); }
void Gunflashes::SetUnderflashShadowRadius(float radius) { g_gunflashConfig.setUnderflashShadow(g_gunflashConfig.getUnderflashShadowID(), g_gunflashConfig.getUnderflashShadowIntensity(), radius, g_gunflashConfig.getUnderflashShadowAngle()); }
void Gunflashes::SetUnderFlashShadowAngle(float angle) { g_gunflashConfig.setUnderflashShadow(g_gunflashConfig.getUnderflashShadowID(), g_gunflashConfig.getUnderflashShadowIntensity(), g_gunflashConfig.getUnderflashShadowRadius(), angle); }
void Gunflashes::SetUnderflashOffsetX(float x) { g_gunflashConfig.setUnderflashOffset(x, g_gunflashConfig.getUnderflashOffsetY(), g_gunflashConfig.getUnderflashOffsetZ()); }
void Gunflashes::SetUnderflashOffsetY(float y) { g_gunflashConfig.setUnderflashOffset(g_gunflashConfig.getUnderflashOffsetX(), y, g_gunflashConfig.getUnderflashOffsetZ()); }
void Gunflashes::SetUnderflashOffsetZ(float z) { g_gunflashConfig.setUnderflashOffset(g_gunflashConfig.getUnderflashOffsetX(), g_gunflashConfig.getUnderflashOffsetY(), z); }

void Gunflashes::AddDefaultWeaponData()
{
	for (int weaponID = WEAPONTYPE_PISTOL; weaponID <= WEAPONTYPE_SNIPERRIFLE; ++weaponID) {
		weaponArray[weaponID] = WeaponData();
	}
	weaponArray[WEAPONTYPE_MINIGUN] = WeaponData();
}


void Gunflashes::UpdateWeaponData(unsigned int weaponID, const char* particle, bool rotate, bool smoke, bool underFlash)
{
	if (weaponID < weaponArraySize)
	{
		weaponArray[weaponID] = WeaponData(particle, rotate, smoke, underFlash);
	}
}


void Gunflashes::Setup(bool sampFix)
{
	patch::SetUChar(0x741353, 0); // Add gunflash for cuntgun

	patch::Nop(0x73306D, 9); // Remove default gunflashes (brightHand = 0)
	patch::Nop(0x7330FF, 9); // Remove default gunflashes (bRightHand = 1)
	patch::SetUShort(0x5DF425, 0xE990); // Remove default gunflashes 

	patch::RedirectCall(0x742299, DoDriveByGunflash);
	patch::RedirectJump(0x4A0DE0, MyTriggerGunflash);

	patch::SetPointer(0x86D744, (sampFix) ? MyProcessUseGunTaskSAMP : MyProcessUseGunTask);

	AddDefaultWeaponData();
	//ReadSettings();

	WeaponFx::Setup();
	Events::pedRenderEvent.before += ProcessPedRender;
}

void Gunflashes::ProcessPerFrame() {
	for (int i = 0; i < CPools::ms_pPedPool->m_nSize; i++) {
		CPed* ped = CPools::ms_pPedPool->GetAt(i);
		if (ped)
			pedExt.Get(ped).ClearShots();
	}
}

bool __fastcall Gunflashes::MyProcessUseGunTaskSAMP(CTaskSimpleUseGun* task, int, CPed* ped)
{
	//disabled for sa-mp
	//if (task->m_pWeaponInfo == CWeaponInfo::GetWeaponInfo(ped->GetWeapon()->m_eWeaponType, ped->GetWeaponSkill()))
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
		//*reinterpret_cast<unsigned char *>(&task->m_nFlags) = 0;
		task->bRightHand = false;
		task->bLefttHand = false;
	}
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
		//*reinterpret_cast<unsigned char *>(&task->m_nFlags) = 0;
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

void __fastcall Gunflashes::MyTriggerGunflash(Fx_c* fx, int, CEntity* entity, CVector& origin, CVector& target, bool doGunflash) {
	if (entity && entity->m_nType == ENTITY_TYPE_PED) {
		CPed* owner = reinterpret_cast<CPed*>(entity);

		auto& pedExtData = pedExt.Get(owner);
		// Both hands can fire in the same frame, don't clear the other one
		(bLeftHand ? pedExtData.bLeftHandGunflashThisFrame : pedExtData.bRightHandGunflashThisFrame) = true;
	}
	else {

		if (CVector::Distance(target, origin) > 0.0f) {
			const char* flashName = g_gunflashConfig.getDefaultGunflashParticleName();
			const char* smokeName = g_gunflashConfig.getDefaultGunflashSmokeParticleName();
			RwMatrix fxMat;
			fx->CreateMatFromVec(&fxMat, &origin, &target);
			RwV3d offset = { 0.0f, 0.0f, 0.0f };
			FxSystem_c* gunflashFx = g_fxMan.CreateFxSystem(const_cast<char*>(flashName), &offset, &fxMat, false);
			if (gunflashFx) {
				if (MixSets::G_GunflashEmissionMult > -1.0f) gunflashFx->SetRateMult(MixSets::G_GunflashEmissionMult);
				gunflashFx->CopyParentMatrix();
				gunflashFx->PlayAndKill();
			}
			FxSystem_c* smokeFx = g_fxMan.CreateFxSystem(const_cast<char*>(smokeName), &offset, &fxMat, false);
			if (smokeFx) {
				smokeFx->CopyParentMatrix();
				smokeFx->PlayAndKill();
			}
		}
	}
	bLeftHand = false;
}

/* Functions that are useful for debugging
template<typename T>
static void WriteToDesktopFile(const T& data, const std::string& dataName = "")
{
	TCHAR desktopPath[MAX_PATH];
	if (SUCCEEDED(SHGetFolderPath(NULL, CSIDL_DESKTOP, NULL, 0, desktopPath)))
	{
		std::string filePath = std::string(desktopPath) + "\\debugFile.txt";

		std::ofstream outputFile(filePath.c_str(), std::ios::app);
		if (outputFile.is_open())
		{
			outputFile << dataName << data << "\n";

			outputFile.close();
		}
	}
}

static void DebugPedAnim(CPed* ped)
{
	if (ped->m_pRwClump)
	{
		unsigned int totalAnims = RpAnimBlendClumpGetNumAssociations(ped->m_pRwClump);
		if (totalAnims > 0)
		{
			CAnimBlendAssociation* association = RpAnimBlendClumpGetFirstAssociation(ped->m_pRwClump);
			while (association)
			{
				WriteToDesktopFile(association->m_pHierarchy->m_hashKey, "Anim Hash ID: ");
				association = RpAnimBlendGetNextAssociation(association);
			}
		}
	}
}
*/

// Muzzle position relative to the hand bone
static RwV3d GetMuzzleOffset(const CWeaponInfo* weaponInfo, bool leftHand)
{
	RwV3d offset = weaponInfo->m_vecFireOffset;
	if (leftHand) {
		// Same as CVisibilityPlugins::RenderWeaponPedsForPC places the second weapon:
		// moved by (0.04, -0.05, 0.0), then rotated by 180 degrees around X
		offset = { offset.x + 0.04f, 0.05f - offset.y, -offset.z };
	}
	return offset;
}

void Gunflashes::DrawUnderflash(CPed* ped, int handBone) {
	const RwMatrix* hand = WeaponFx::GetBoneMatrix(ped, handBone);
	if (!hand) return;

	const auto& cfg = g_gunflashConfig;
	const CMatrix& pedMatrix = ped->GetMatrix();

	// The offset is set up for a ped which shoots forward, turn it to where the weapon points
	const rigid::Vec aim = rigid::DirToLocal(pedMatrix, hand->right);
	const float aimLength = std::sqrt(aim.x * aim.x + aim.y * aim.y);
	const float aimX = aimLength > 0.1f ? aim.x / aimLength : 0.0f;
	const float aimY = aimLength > 0.1f ? aim.y / aimLength : 1.0f;

	const rigid::Vec offset = {
		cfg.getUnderflashOffsetX() * aimY + cfg.getUnderflashOffsetY() * aimX,
		cfg.getUnderflashOffsetY() * aimY - cfg.getUnderflashOffsetX() * aimX,
		cfg.getUnderflashOffsetZ()
	};

	CVector lightAndShadowPos;
	rigid::Store(lightAndShadowPos, rigid::PointToWorld(pedMatrix, offset));

	const auto& color = cfg.getUnderflashColor();
	const float shadowRadius = cfg.getUnderflashShadowRadius();
	const float shadowAngle = cfg.getUnderflashShadowAngle();
	const int shadowID = cfg.getUnderflashShadowID();
	const int shadowIntensity = cfg.getUnderflashShadowIntensity();
	const float lightRange = cfg.getUnderflashLightRange();

	const float angleRad = DegToRad(shadowAngle);
	const float frontX = std::cos(angleRad) * shadowRadius;
	const float frontY = std::sin(angleRad) * shadowRadius;
	const float sideX = -frontY;
	const float sideY = frontX;

	//Command<Commands::DRAW_SHADOW>(
	//    shadowID, x, y, z, shadowAngle, shadowRadius, shadowIntensity,
	//    color.r, color.g, color.b);
	//Command<Commands::DRAW_LIGHT_WITH_RANGE>(x, y, z, color.r, color.g, color.b, range);

	// see eShadowTextureType for shadow types
	CShadows::StoreShadowToBeRendered(
		static_cast<unsigned char>(shadowID),
		&lightAndShadowPos,
		frontX, frontY,
		sideX, sideY,
		static_cast<short>(shadowIntensity),
		color.r, color.g, color.b);

	CPointLights::AddLight(
		ePointLightType::PLTYPE_POINTLIGHT,
		lightAndShadowPos,
		CVector(0.0F, 0.0F, 0.0F),
		lightRange,
		color.r,
		color.g,
		color.b,
		RwFogType::rwFOGTYPENAFOGTYPE,
		true,
		nullptr
	);
}

void Gunflashes::CreateGunflashEffects(CPed* ped, bool leftHand) {
	const auto weaponType = ped->GetWeapon()->m_eWeaponType;
	const unsigned int weaponID = weaponType;
	const WeaponData& weapon = (weaponID < weaponArraySize) ? weaponArray[weaponID] : defaultWeaponDataObj;
	const CWeaponInfo* weaponInfo = CWeaponInfo::GetWeaponInfo(weaponType, ped->GetWeaponSkill(weaponType));

	const int handBone = leftHand ? BONE_LEFTWRIST : BONE_RIGHTWRIST;
	const RwV3d muzzle = GetMuzzleOffset(weaponInfo, leftHand);

	const FxSpace flashSpace = g_gunflashConfig.isLocalParticleFixEnabled() ? FxSpace::Local : FxSpace::Carried;
	WeaponFx::Spawn(ped, handBone, weapon.particleName, muzzle, flashSpace, weapon.rotate, MixSets::G_GunflashEmissionMult);

	// m_pVehicle is still set after the ped has left it
	const bool inFastVehicle = ped->bInVehicle && ped->m_pVehicle
		&& ped->m_pVehicle->m_vecMoveSpeed.Magnitude() >= MAX_VEHICLE_SPEED_FOR_SMOKE;
	if (weapon.smoke && !inFastVehicle)
		WeaponFx::Spawn(ped, handBone, g_gunflashConfig.getDefaultGunflashSmokeParticleName(), muzzle, FxSpace::World, false, -1.0f);

	if (weapon.underFlash && g_gunflashConfig.isGunflashLowerLightEnabled()) {
		auto& pedExtData = pedExt.Get(ped);
		pedExtData.underflashEndTime = CTimer::m_snTimeInMilliseconds + UNDERFLASH_DURATION_MS;
		pedExtData.underflashBone = handBone;
	}
}

void Gunflashes::ProcessPedRender(CPed* ped) {
	WeaponFx::FollowPed(ped);

	auto& pedExtData = pedExt.Get(ped);
	const bool leftHandFired = pedExtData.bLeftHandGunflashThisFrame;
	const bool rightHandFired = pedExtData.bRightHandGunflashThisFrame;
	pedExtData.ClearShots(); // Peds are rendered more than once per frame if there is a mirror

	if (leftHandFired) CreateGunflashEffects(ped, true);
	if (rightHandFired) CreateGunflashEffects(ped, false);

	if (CTimer::m_snTimeInMilliseconds < pedExtData.underflashEndTime)
		DrawUnderflash(ped, pedExtData.underflashBone);
}
