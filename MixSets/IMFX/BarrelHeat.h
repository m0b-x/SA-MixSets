#pragma once
#include <algorithm>

/*
	How hot the barrel of a weapon is, for BarrelSmoke. Doesn't use anything from the game, like RigidPose.h.
	All times are in milliseconds.

	Every shot adds 1, every second without one takes COOLING away. So it needs a long burst of an automatic weapon,
	about 15 shots with a pistol, and a pump shotgun never gets hot.
*/
class BarrelHeat {
public:
	void OnShot(unsigned int now) {
		heat = (std::min)(Get(now) + 1.0f, MAX_HEAT);
		lastShot = now;
	}

	float Get(unsigned int now) const {
		return (std::max)(heat - (now - lastShot) / 1000.0f * COOLING, 0.0f);
	}

	// Longer than the time between two shots of the slow weapons
	bool HasStoppedFiring(unsigned int now) const {
		return now - lastShot >= PAUSE;
	}

	// How long it smokes, 0 = not hot enough
	unsigned int GetSmokeTime(unsigned int now) const {
		const float current = Get(now);
		if (current < SMOKING_HEAT)
			return 0;
		const float share = (current - SMOKING_HEAT) / (MAX_HEAT - SMOKING_HEAT);
		return MIN_SMOKE_TIME + static_cast<unsigned int>((MAX_SMOKE_TIME - MIN_SMOKE_TIME) * share);
	}

private:
	static constexpr float COOLING = 1.0f;
	static constexpr float SMOKING_HEAT = 10.0f;
	static constexpr float MAX_HEAT = 30.0f;
	static constexpr unsigned int PAUSE = 400;
	static constexpr unsigned int MIN_SMOKE_TIME = 2000;
	static constexpr unsigned int MAX_SMOKE_TIME = 4500;

	float heat = 0.0f;
	unsigned int lastShot = 0;
};
