#pragma once
#include <istream>

// One line of [IMFX_Gunflashes]
struct WeaponData {
	const char* particleName = "gunflash"; // nullptr = no effects at all, for rocket launchers without a line
	bool rotate = true;
	float smoke = 1.0f;      // Amounts: 0 = off, 1 = normal, 0.5 = half, 2 = double
	float underFlash = 1.0f;

	static constexpr float MAX_AMOUNT = 4.0f;

	// The columns after the name of the particle. The ones which are left out or wrong are 1
	void ReadColumns(std::istream& line) {
		float rotation = 1.0f;
		for (float* column : { &rotation, &smoke, &underFlash }) {
			float value;
			if (!(line >> value))
				break;
			if (value >= 0.0f)
				*column = value < MAX_AMOUNT ? value : MAX_AMOUNT;
		}
		rotate = rotation != 0.0f;
	}
};
