#include "MuzzleLight.h"
#include "RigidPose.h"
#include "ShotLight.h"
#include "WeaponFx.h"
#include "../SurfaceLight.h"
#include "game_sa\common.h"
#include "game_sa\CCamera.h"
#include "game_sa\CClock.h"
#include "game_sa\CGame.h"
#include "game_sa\CGeneral.h"
#include "game_sa\CPointLights.h"
#include "game_sa\CTimer.h"
#include "game_sa\CVehicle.h"
#include "game_sa\CWaterLevel.h"
#include "game_sa\CWorld.h"
#include <algorithm>
#include <cmath>
#include <vector>

using namespace plugin;

namespace {
	// The game has 32 point lights and 48 shadows per frame, for everything
	constexpr size_t MAX_LIGHTS = 10;
	constexpr float MAX_DISTANCE = 60.0f;
	constexpr float FADE_DISTANCE = 15.0f; // Fades out over the last meters of MAX_DISTANCE
	// Ground which is further below the weapon isn't lit
	constexpr float GROUND_DEPTH = 4.0f;

	struct Shot {
		CPed* ped;
		int boneId;
		RwV3d muzzle; // Relative to the bone
		float amount; // Changes brightness and size, see ShotLight.h
		unsigned int time;
	};

	struct Light {
		CVector source; // Surely not inside of a wall, unlike the muzzle and the hand
		CVector pos;
		float aimX, aimY; // Horizontal direction of the weapon
		float distance;   // To the camera
		float brightness; // Times the color
		float range, groundRadius;
	};

	std::vector<Shot> shots; // Last one of each ped
	std::vector<Light> lights; // Only used in PlaceLights, kept to not allocate every frame

	// CWorld::ProcessPedsAfterPreRender call in Idle
	CdeclEvent<AddressList<0x53EA03, H_CALL>, PRIORITY_AFTER, ArgPickNone, void()> afterPreRenderEvent;

	// The bounding box is rotated with the vehicle, so wheelies, slopes and vehicles on their roof are still on the ground
	float GetLowestPoint(const CMatrix& matrix, const CBoundingBox& box) {
		return matrix.pos.z
			+ (std::min)(matrix.right.z * box.m_vecMin.x, matrix.right.z * box.m_vecMax.x)
			+ (std::min)(matrix.up.z * box.m_vecMin.y, matrix.up.z * box.m_vecMax.y)
			+ (std::min)(matrix.at.z * box.m_vecMin.z, matrix.at.z * box.m_vecMax.z);
	}

	bool IsCloseToGround(CVehicle* vehicle, float maxHeight) {
		const CMatrix& matrix = *vehicle->m_matrix;
		const CVector& pos = matrix.pos;
		const float lowestGround = GetLowestPoint(matrix, vehicle->GetColModel()->m_boundBox) - maxHeight;

		// Boats have only water below them
		float waterLevel;
		if (CWaterLevel::GetWaterLevelNoWaves(pos.x, pos.y, pos.z, &waterLevel) && waterLevel >= lowestGround)
			return true;

		// With objects, most custom maps of SA-MP consist of them
		CColPoint colPoint;
		CEntity* ground = nullptr;
		return CWorld::ProcessVerticalLine(pos, lowestGround, colPoint, ground, true, false, false, true, true, false, nullptr);
	}

	void AddVisibleLight(const Shot& shot, float night, float fade) {
		const auto& cfg = MuzzleLight::settings;
		const float amount = ShotLight::AddNight(shot.amount, cfg.nightBoost, night);
		if (amount <= 0.0f)
			return;
		const RwMatrix* bone = WeaponFx::GetBoneMatrix(shot.ped, shot.boneId);
		if (!bone)
			return;

		// Updates the bones if the ped is off screen, does nothing if they are already final
		RwV3d bonePos;
		shot.ped->GetBonePosition(bonePos, shot.boneId, true);

		Light light;
		light.source = bonePos;
		if (!shot.ped->bInVehicle) {
			light.source.x = shot.ped->GetPosition().x;
			light.source.y = shot.ped->GetPosition().y;
		}
		const rigid::Vec offset = { shot.muzzle.x + cfg.forwardOffset, shot.muzzle.y, shot.muzzle.z };
		rigid::Store(light.pos, rigid::PointToWorld(*bone, offset));

		light.distance = CVector::Distance(light.pos, TheCamera.GetPosition());
		if (light.distance >= MAX_DISTANCE)
			return;
		const float size = ShotLight::GetSize(amount);
		light.range = cfg.lightRange * size;
		light.groundRadius = cfg.groundRadius * size;
		if (!TheCamera.IsSphereVisible(light.pos, (std::max)({ light.range, light.groundRadius, GROUND_DEPTH })))
			return;

		// m_pVehicle is still set after the ped has left it
		if (cfg.vehicleGroundCheck && shot.ped->bInVehicle && shot.ped->m_pVehicle
			&& !IsCloseToGround(shot.ped->m_pVehicle, cfg.vehicleMaxHeight))
			return;

		const float aimLength = std::hypot(bone->right.x, bone->right.y);
		light.aimX = aimLength > 0.01f ? bone->right.x / aimLength : 1.0f;
		light.aimY = aimLength > 0.01f ? bone->right.y / aimLength : 0.0f;
		light.brightness = ShotLight::LimitBrightness(amount, (std::max)({ cfg.red, cfg.green, cfg.blue }))
			* fade * (std::min)((MAX_DISTANCE - light.distance) / FADE_DISTANCE, 1.0f);
		lights.push_back(light);
	}

	void Place(const Light& light) {
		const auto& cfg = MuzzleLight::settings;
		const float red = cfg.red * light.brightness;
		const float green = cfg.green * light.brightness;
		const float blue = cfg.blue * light.brightness;

		// Colors are 0-1 here
		CPointLights::AddLight(PLTYPE_POINTLIGHT, light.pos, CVector(0.0f, 0.0f, 0.0f), light.range,
			red / 255.0f, green / 255.0f, blue / 255.0f, 0, false, nullptr);

		const float angle = DegToRad(cfg.groundAngle);
		const float frontX = (light.aimX * std::cos(angle) - light.aimY * std::sin(angle)) * light.groundRadius;
		const float frontY = (light.aimX * std::sin(angle) + light.aimY * std::cos(angle)) * light.groundRadius;

		// Additive, so the intensity (alpha) is not used
		CShadows::StoreShadowToBeRendered(SHADOW_ADDITIVE,
			cfg.groundTexture == SHADOWTEX_HEADLIGHTS ? gpShadowHeadLightsTex : gpShadowExplosionTex,
			&light.pos, frontX, frontY, frontY, -frontX, 255,
			static_cast<unsigned char>(red), static_cast<unsigned char>(green), static_cast<unsigned char>(blue),
			GROUND_DEPTH, false, 1.0f, nullptr, false);

		if (cfg.walls)
			SurfaceLight::Add({ light.source, light.pos, light.groundRadius, red, green, blue, gpShadowExplosionTex });
	}

	void PlaceLights() {
		if (shots.empty())
			return;

		const unsigned int now = CTimer::m_snTimeInMilliseconds;
		const unsigned int duration = MuzzleLight::settings.duration;
		std::erase_if(shots, [=](const Shot& shot) { return now - shot.time >= duration; });

		lights.clear();
		const float night = MuzzleLight::GetNight();
		for (const auto& shot : shots)
			AddVisibleLight(shot, night, 1.0f - static_cast<float>(now - shot.time) / duration);

		if (lights.size() > MAX_LIGHTS) {
			std::nth_element(lights.begin(), lights.begin() + MAX_LIGHTS, lights.end(),
				[](const Light& a, const Light& b) { return a.distance < b.distance; });
			lights.resize(MAX_LIGHTS);
		}
		for (const auto& light : lights)
			Place(light);
	}

	void ForgetPed(CPed* ped) {
		std::erase_if(shots, [ped](const Shot& shot) { return shot.ped == ped; });
	}
}

float MuzzleLight::GetNight() {
	return CGame::currArea == 0 ? ShotLight::GetNight(CClock::ms_nGameClockHours, CClock::ms_nGameClockMinutes) : 0.0f;
}

void MuzzleLight::Setup() {
	afterPreRenderEvent += PlaceLights;
	Events::pedDtorEvent.before += ForgetPed;
}

void MuzzleLight::OnShot(CPed* ped, int boneId, const RwV3d& muzzle, float amount) {
	if (!settings.enabled || amount <= 0.0f)
		return;
	if (settings.variation > 0.0f)
		amount = ShotLight::GetAmount(amount, settings.variation, CGeneral::GetRandomNumberInRange(-1.0f, 1.0f));
	ForgetPed(ped);
	shots.push_back({ ped, boneId, muzzle, amount, CTimer::m_snTimeInMilliseconds });
}
