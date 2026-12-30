#pragma once

/*
	GunflashOptimize: fewer particles for weapons that fire fast and for shooters that are far away.
	Doesn't use anything from the game, like RigidPose.h.

	The smoke is what gets expensive. A minigun fires 20-30 times per second and the particles of the smoke
	can live for several seconds, so hundreds of them pile up at the muzzle, each covering a big part of the
	screen. The flash itself is gone after a few frames, so it is never skipped.
*/
enum class GunflashOptimize {
	Off,
	Always,
	LowFps // Only while the FPS is below `minFps`
};

class GunflashLimits {
public:
	GunflashOptimize mode = GunflashOptimize::Off;
	unsigned int smokeInterval = 100; // Milliseconds between two smokes of the same hand
	float minFps = 50.0f;

	bool IsActive() const {
		return mode == GunflashOptimize::Always || (mode == GunflashOptimize::LowFps && lowFps);
	}

	// Call once per frame, with the real duration of the last one
	void OnFrame(float milliseconds) {
		if (mode != GunflashOptimize::LowFps || milliseconds <= 0.0f || milliseconds > MAX_FRAME)
			return; // Longer ones are loading screens or the game was paused

		const float weight = milliseconds < AVERAGE_TIME ? milliseconds / AVERAGE_TIME : 1.0f;
		averageFrame = averageFrame > 0.0f ? averageFrame + (milliseconds - averageFrame) * weight : milliseconds;

		// Less smoke raises the FPS, which must not bring the smoke back right away
		const float fps = 1000.0f / averageFrame;
		if (fps < minFps) {
			lowFps = true;
			timeRecovered = 0.0f;
		}
		else if (lowFps) {
			timeRecovered = fps >= minFps * RECOVERED_FPS ? timeRecovered + milliseconds : 0.0f;
			lowFps = timeRecovered < RECOVERY_TIME;
		}
	}

	// `lastSmokeTime` belongs to the hand and is updated if the smoke is allowed
	bool AllowSmoke(unsigned int& lastSmokeTime, unsigned int now) const {
		if (IsActive() && now - lastSmokeTime < smokeInterval)
			return false;
		lastSmokeTime = now;
		return true;
	}

	// Share of the flash's particles to create at this distance to the camera, 0.5 - 1
	float GetFlashScale(float distance) const {
		if (!IsActive() || distance <= FULL_DISTANCE)
			return 1.0f;
		if (distance >= HALF_DISTANCE)
			return 0.5f;
		return 1.0f - 0.5f * (distance - FULL_DISTANCE) / (HALF_DISTANCE - FULL_DISTANCE);
	}

private:
	static constexpr float FULL_DISTANCE = 25.0f;
	static constexpr float HALF_DISTANCE = 100.0f;

	static constexpr float MAX_FRAME = 250.0f;     // Milliseconds
	static constexpr float AVERAGE_TIME = 500.0f;  // Milliseconds
	static constexpr float RECOVERY_TIME = 3000.0f; // Milliseconds
	static constexpr float RECOVERED_FPS = 1.1f;   // Relative to minFps

	float averageFrame = 0.0f;
	float timeRecovered = 0.0f;
	bool lowFps = false;
};
