#pragma once

/*
	Keeps the exhaust flash of a backfire on the vehicle.

	Soundize decides when a vehicle backfires, VehFuncs draws it: it plays "backfire" and "backfire_high",
	or "gunflash" if effects.fxp doesn't have them. The effect is attached to the matrix of the vehicle, so
	new particles are at the exhaust, but then they stay in the world while the vehicle drives away.
	They live for 20-25 ms: gone before the next frame at 30 FPS, left behind for a few frames at more.

	Neither of the two mods is patched, their effects are recognized in the list of the game.
*/
class BackfireFx {
public:
	static inline bool enabled = false;

	static void Setup();
};
