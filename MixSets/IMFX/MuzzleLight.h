#pragma once
#include "plugin.h"
#include "game_sa\CPed.h"
#include "game_sa\CShadows.h"

/*
	The light of a gunshot ("underflash"): a point light for peds, vehicles and objects,
	and a light patch on the ground, because point lights don't affect the map.

	Shots are only recorded when they are fired. The lights are placed once per frame for all peds,
	after PreRender (bones are final) and before anything is drawn, so:
	  - they are at the muzzle, whatever the ped, weapon, animation or vehicle is;
	  - they light everything around, not only what happens to be drawn after the shooter;
	  - they work for shooters which aren't drawn themselves (off screen, first person view);
	  - only the closest visible ones are used, the game has few slots and other things need them too.
*/
struct MuzzleLightSettings {
	bool enabled = false;
	int red = 70, green = 55, blue = 22; // 0-255
	int duration = 60;                   // Milliseconds, fades out during this time
	float forwardOffset = 0.3f;          // From the muzzle, along the barrel
	float lightRange = 3.5f;
	int groundTexture = SHADOWTEX_EXPLOSION; // Or SHADOWTEX_HEADLIGHTS, others are dark
	float groundRadius = 2.5f;
	float groundAngle = 0.0f;            // Degrees, relative to where the weapon points
	bool vehicleGroundCheck = false;     // No light from vehicles which are higher than vehicleMaxHeight
	float vehicleMaxHeight = 1.0f;       // From the lowest point of the vehicle to the ground or water
	float variation = 0.0f;              // Of each shot, 0-1
	float nightBoost = 1.0f;             // Times the normal light, 1 = like at day
	bool walls = false;                  // Also lights walls and ceilings, needs SurfaceLight::Setup
};

class MuzzleLight {
public:
	static inline MuzzleLightSettings settings;

	static void Setup();

	// `muzzle` is relative to the bone, with the barrel along X. `amount` is the light of the weapon, see WeaponData
	static void OnShot(CPed* ped, int boneId, const RwV3d& muzzle, float amount);

	// 0 = day, 1 = night. The light inside of buildings is the same at night, so there it is always 0
	static float GetNight();
};
