#include "BarrelSmoke.h"
#include "BarrelHeat.h"
#include "MuzzleLight.h"
#include "WeaponFx.h"
#include "game_sa\common.h"
#include "game_sa\CCamera.h"
#include "game_sa\CGeneral.h"
#include "game_sa\CTimer.h"
#include "game_sa\Fx_c.h"
#include <algorithm>
#include <cmath>
#include <vector>

using namespace plugin;

namespace {
	constexpr float MAX_DISTANCE = 25.0f; // To the camera. The trail is only some centimeters wide
	constexpr int MAX_TRAILS = 5;         // Each one has up to 90 particles, of 1000 in the whole game. The player always gets one
	constexpr float PARTICLES = 30.0f;    // Per second, more with more smoke
	constexpr float MAX_MORE = 2.0f;
	constexpr float LIFE = 0.3f;          // Times the 5 seconds of the effect
	constexpr float RISE_SPEED = 0.25f;   // m/s
	constexpr float WAVER_SPEED = 0.05f;  // m/s, all particles together to the sides
	constexpr float SPREAD_SPEED = 0.04f; // m/s, each one for itself, so the trail gets wider and thinner
	constexpr float OPACITY = 0.5f;       // Of the first particles
	constexpr float NIGHT_BRIGHTNESS = 0.75f; // The game makes all smoke darker at night, but not as dark as the map

	struct Barrel {
		CPed* ped;
		int boneId;
		eWeaponType weapon;
		RwV3d muzzle;
		float amount;
		BarrelHeat heat;
		bool isFiring;
		unsigned int smokeStart;
		unsigned int smokeTime;  // 0 = no smoke
		unsigned int lastFrame;  // Peds are rendered more than once per frame if there is a mirror
		float pendingParticles;
	};

	struct Effect {
		FxSystem_c* fx;
		float size; // Of a particle of 10 cm
	};

	bool isEnabled = false;
	std::vector<Barrel> barrels;

	void ForgetPed(CPed* ped) {
		std::erase_if(barrels, [ped](const Barrel& barrel) { return barrel.ped == ped; });
	}

	Effect GetEffect() {
		if (g_fx.m_pPrtSand)
			return { g_fx.m_pPrtSand, 0.01f };
		return { g_fx.m_pPrtSmokeII3expand, 0.02f };
	}

	bool IsSmoking(const Barrel& barrel, unsigned int now) {
		return now - barrel.smokeStart < barrel.smokeTime;
	}

	void StartSmoke(Barrel& barrel, unsigned int now) {
		CPed* ped = barrel.ped;
		if (ped->bInVehicle || CVector::Distance(ped->GetPosition(), TheCamera.GetPosition()) > MAX_DISTANCE)
			return;
		if (std::ranges::count_if(barrels, [now](const Barrel& b) { return IsSmoking(b, now); }) >= MAX_TRAILS && ped != FindPlayerPed())
			return;
		barrel.smokeStart = now;
		barrel.smokeTime = barrel.heat.GetSmokeTime(now);
		barrel.pendingParticles = 0.0f;
	}

	void EmitSmoke(Barrel& barrel, unsigned int now) {
		const RwMatrix* bone = WeaponFx::GetBoneMatrix(barrel.ped, barrel.boneId);
		const Effect effect = GetEffect();
		if (!bone || !effect.fx)
			return;

		RwV3d position;
		RwV3dTransformPoint(&position, &barrel.muzzle, bone);
		const float seconds = now / 1000.0f;
		const float waverX = std::sin(seconds * 3.1f) * WAVER_SPEED, waverY = std::sin(seconds * 4.3f) * WAVER_SPEED;
		const float share = static_cast<float>(now - barrel.smokeStart) / barrel.smokeTime;
		const float opacity = OPACITY * (std::min)(barrel.amount, 1.0f) * (1.0f - share * share);
		const float brightness = 1.0f - MuzzleLight::GetNight() * (1.0f - NIGHT_BRIGHTNESS);
		FxPrtMult_c look(brightness, brightness, brightness, opacity, effect.size, 1.0f, LIFE);

		barrel.pendingParticles += PARTICLES * std::clamp(barrel.amount, 1.0f, MAX_MORE) * CTimer::ms_fTimeStep * 0.02f;
		for (; barrel.pendingParticles >= 1.0f; barrel.pendingParticles -= 1.0f) {
			RwV3d velocity = { waverX + CGeneral::GetRandomNumberInRange(-SPREAD_SPEED, SPREAD_SPEED), waverY + CGeneral::GetRandomNumberInRange(-SPREAD_SPEED, SPREAD_SPEED), RISE_SPEED };
			effect.fx->AddParticle(&position, &velocity, 0.0f, &look, -1.0f, barrel.ped->m_fContactSurfaceBrightness, 0.6f, false);
		}
	}
}

void BarrelSmoke::Setup(bool enabled) {
	static bool installed = false;
	if (enabled && !installed) {
		installed = true;
		Events::pedDtorEvent.before += ForgetPed;
	}
	isEnabled = enabled;
	if (!enabled)
		barrels.clear();
}

void BarrelSmoke::OnShot(CPed* ped, int boneId, const RwV3d& muzzle, float amount) {
	if (!isEnabled || amount <= 0.0f)
		return;

	const unsigned int now = CTimer::m_snTimeInMilliseconds;
	std::erase_if(barrels, [=](const Barrel& barrel) { return barrel.heat.Get(now) <= 0.0f; });

	const eWeaponType weapon = ped->GetWeapon()->m_eWeaponType;
	auto barrel = std::ranges::find_if(barrels, [=](const Barrel& b) { return b.ped == ped && b.boneId == boneId; });
	if (barrel == barrels.end())
		barrel = barrels.insert(barrels.end(), Barrel{ ped, boneId, weapon });
	else if (barrel->weapon != weapon)
		*barrel = { ped, boneId, weapon };

	barrel->muzzle = muzzle;
	barrel->amount = amount;
	barrel->heat.OnShot(now);
	barrel->isFiring = true;
	barrel->smokeTime = 0;
}

void BarrelSmoke::OnPedRender(CPed* ped) {
	if (barrels.empty())
		return;

	const unsigned int now = CTimer::m_snTimeInMilliseconds;
	std::erase_if(barrels, [=](const Barrel& barrel) {
		return barrel.ped == ped && (!ped->m_pWeaponObject || ped->GetWeapon()->m_eWeaponType != barrel.weapon);
	});
	for (Barrel& barrel : barrels) {
		if (barrel.ped != ped)
			continue;
		if (barrel.isFiring && barrel.heat.HasStoppedFiring(now)) {
			barrel.isFiring = false;
			StartSmoke(barrel, now);
		}
		if (IsSmoking(barrel, now) && !ped->bInVehicle && barrel.lastFrame != CTimer::m_FrameCounter) {
			barrel.lastFrame = CTimer::m_FrameCounter;
			EmitSmoke(barrel, now);
		}
	}
}
