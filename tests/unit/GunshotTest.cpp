// MixSets/IMFX: ShotLight.h, BarrelHeat.h and WeaponData.h
#include "../../MixSets/IMFX/BarrelHeat.h"
#include "../../MixSets/IMFX/ShotLight.h"
#include "../../MixSets/IMFX/WeaponData.h"
#include "Check.h"
#include <cmath>
#include <sstream>

namespace {
	bool IsClose(float a, float b) { return std::fabs(a - b) < 0.001f; }

	WeaponData Read(const char* columns) {
		std::istringstream line(columns);
		WeaponData data;
		data.ReadColumns(line);
		return data;
	}

	void CheckColumns(const char* columns, bool rotate, float smoke, float underFlash) {
		const WeaponData data = Read(columns);
		Check(data.rotate == rotate && data.smoke == smoke && data.underFlash == underFlash,
			"\"%s\" is %d %g %g", columns, data.rotate, data.smoke, data.underFlash);
	}

	void TestWeaponLines() {
		// Like in inis from before there were amounts
		CheckColumns("1 1 1", true, 1, 1);
		CheckColumns("\t1\t1 \t0", true, 1, 0);
		CheckColumns("0 0 0", false, 0, 0);
		CheckColumns("1 0", true, 0, 1);
		CheckColumns("", true, 1, 1);
		CheckColumns("1 1 1\t# (gunflash 1 1) particle", true, 1, 1);
		CheckColumns("1 1 # comment", true, 1, 1);

		CheckColumns("1 0.5 2", true, 0.5f, 2);
		CheckColumns("0 2 .25", false, 2, 0.25f);
		CheckColumns("1 100 1e9", true, WeaponData::MAX_AMOUNT, WeaponData::MAX_AMOUNT);

		// Wrong ones don't turn anything off
		CheckColumns("1 -1 -0.5", true, 1, 1);
		CheckColumns("yes 0 0", true, 1, 1);
		CheckColumns("1 nan nan", true, 1, 1);
		CheckColumns("1 0.5 double", true, 0.5f, 1);
	}

	void TestNight() {
		using ShotLight::GetNight;
		for (int hours : { 21, 22, 23, 0, 1, 5 })
			Check(GetNight(hours, 30) == 1.0f, "night at %d:30 is %g", hours, GetNight(hours, 30));
		for (int hours : { 7, 8, 12, 19 })
			Check(GetNight(hours, 30) == 0.0f, "night at %d:30 is %g", hours, GetNight(hours, 30));
		Check(IsClose(GetNight(6, 30), 0.5f) && IsClose(GetNight(20, 30), 0.5f), "half at 6:30 and 20:30");

		// No jumps, also not at midnight
		float last = GetNight(23, 59);
		for (int minute = 0; minute < 24 * 60; ++minute) {
			const float night = GetNight(minute / 60, minute % 60);
			Check(std::fabs(night - last) < 0.02f, "jumps at %d:%02d", minute / 60, minute % 60);
			last = night;
		}
	}

	void TestLight() {
		// The defaults change nothing at all
		for (float night : { 0.0f, 0.3f, 1.0f })
			Check(ShotLight::AddNight(1.0f, 1.0f, night) == 1.0f, "without a boost");
		Check(ShotLight::GetAmount(1.0f, 0.0f, 0.7f) == 1.0f && ShotLight::GetSize(1.0f) == 1.0f, "amount 1");
		for (int brightest : { 0, 1, 70, 254, 255 })
			Check(ShotLight::LimitBrightness(1.0f, brightest) == 1.0f, "color %d is changed", brightest);

		Check(IsClose(ShotLight::AddNight(0.5f, 2.0f, 1.0f), 1.0f) && ShotLight::AddNight(0.5f, 2.0f, 0.0f) == 0.5f, "twice at night");
		Check(ShotLight::AddNight(1.0f, 0.0f, 1.0f) == 0.0f, "none at night");
		Check(IsClose(ShotLight::AddNight(4.0f, 2.0f, 1.0f), 8.0f) && ShotLight::AddNight(8.0f, 5.0f, 1.0f) == 10.0f, "only extreme settings are limited");

		Check(IsClose(ShotLight::GetAmount(1.0f, 0.3f, 1.0f), 1.3f) && IsClose(ShotLight::GetAmount(1.0f, 0.3f, -1.0f), 0.7f), "30%% brighter or darker");
		Check(IsClose(ShotLight::GetSize(4.0f), 2.0f) && IsClose(ShotLight::GetSize(0.25f), 0.5f), "four times the light, double the size");
		Check(IsClose(ShotLight::LimitBrightness(2.0f, 200) * 200.0f, 255.0f) && ShotLight::LimitBrightness(1.2f, 200) == 1.2f, "as bright as possible");

		for (float amount : { 0.5f, 1.0f, 2.0f })
			for (float variation : { 0.3f, 1.0f })
				for (float random = -1.0f; random <= 1.0f; random += 0.1f) {
					const float varied = ShotLight::GetAmount(amount, variation, random);
					Check(varied >= amount * (1.0f - variation) - 0.001f && varied <= amount * (1.0f + variation) + 0.001f && varied > -0.001f,
						"%g with %g of %g is %g", amount, variation, random, varied);
				}

		// Goes into an unsigned char later
		for (float brightness : { 0.5f, 2.0f, 3.64f, 3.65f, 40.0f })
			for (int brightest : { 1, 70, 200, 255 })
				Check(ShotLight::LimitBrightness(brightness, brightest) * brightest < 255.5f, "%g * %d overflows", brightness, brightest);
	}

	// Time of the last shot
	unsigned int Fire(BarrelHeat& barrel, unsigned int start, int shots, unsigned int interval) {
		for (int i = 0; i < shots; ++i)
			barrel.OnShot(start + i * interval);
		return start + (shots - 1) * interval;
	}

	unsigned int SmokeTimeAfter(int shots, unsigned int interval, unsigned int start = 5000) {
		BarrelHeat barrel;
		const unsigned int last = Fire(barrel, start, shots, interval);
		Check(!barrel.HasStoppedFiring(last) && barrel.HasStoppedFiring(last + 400), "the pause after %d shots", shots);
		return barrel.GetSmokeTime(last + 400);
	}

	void TestBarrel() {
		Check(SmokeTimeAfter(1, 100) == 0 && SmokeTimeAfter(5, 100) == 0, "short bursts don't smoke");
		Check(SmokeTimeAfter(20, 100) > 0, "a long burst smokes");
		Check(SmokeTimeAfter(100, 1000) == 0, "a pump shotgun never smokes");
		Check(SmokeTimeAfter(30, 100) > SmokeTimeAfter(15, 100), "a longer burst smokes longer");
		Check(SmokeTimeAfter(5000, 40) <= 4500, "but not forever");
		Check(SmokeTimeAfter(20, 100, 0xFFFFFF00u) == SmokeTimeAfter(20, 100), "when the clock starts again at 0");

		// Cools down, and a few shots are enough while it is still warm
		BarrelHeat barrel;
		const unsigned int last = Fire(barrel, 0, 20, 100);
		Check(barrel.GetSmokeTime(last + 15000) == 0 && barrel.Get(last + 15000) > 0.0f, "still warm");
		Check(barrel.Get(last + 30000) == 0.0f, "cold again");
		barrel.OnShot(last + 2000);
		Check(barrel.GetSmokeTime(last + 2400) > 0, "smokes again after one more shot");
	}
}

int main() {
	TestWeaponLines();
	TestNight();
	TestLight();
	TestBarrel();
	return Summary("Gunshot");
}
