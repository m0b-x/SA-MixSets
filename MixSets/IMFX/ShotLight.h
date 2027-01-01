#pragma once
#include <algorithm>
#include <cmath>

// How strong the light of a shot is, see MuzzleLight.h. Doesn't use anything from the game, like RigidPose.h.
// An amount of 1 is the color and the sizes of the ini.
namespace ShotLight {
	// 0 = day, 1 = night. Changes from 6:00 to 7:00 and from 20:00 to 21:00, like the game does it for the map
	inline float GetNight(int hours, int minutes) {
		const float time = hours + minutes / 60.0f;
		return std::clamp((std::max)(7.0f - time, time - 20.0f), 0.0f, 1.0f);
	}

	// `random` is between -1 and 1
	inline float GetAmount(float ofWeapon, float variation, float random) {
		return ofWeapon * (1.0f + variation * random);
	}

	inline float AddNight(float amount, float nightBoost, float night) {
		constexpr float MAX_AMOUNT = 10.0f; // More than three times the size, only with several extreme settings together
		return (std::min)(amount * (1.0f + (nightBoost - 1.0f) * night), MAX_AMOUNT);
	}

	// For radius and range. The brightness is the amount itself. Double the amount lights double the area, not four times as much
	inline float GetSize(float amount) {
		return std::sqrt(amount);
	}

	// Without changing the color. `brightest` is the highest of red, green and blue
	inline float LimitBrightness(float brightness, int brightest) {
		return brightness * brightest > 255.0f ? 255.0f / brightest : brightness;
	}
}
