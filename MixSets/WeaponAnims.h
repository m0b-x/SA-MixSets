#pragma once

/*
	Animations of the weapons that weapon.dat gives another style than the original game, like "silenced" for the Uzi.

	A style is a part of an animation file (block), which has to be loaded while it is used. The game doesn't know that
	weapon.dat needs it: the block to load with a weapon model is in default.ide, only one per model, colt45 for the Uzi.
	With another one in weapon.dat it crashes as soon as the weapon is used, unless something else has loaded that block.

	Load compares both, and loads the blocks that the models don't load themselves. They stay in memory, as the game does it
	with the walk styles of the player: it is only about the few that are really needed, none with the original weapon.dat.
	There is nothing to hook, and scripts can load and release the same blocks without a conflict.
*/
class WeaponAnims {
public:
	// Has to be called again when weapon.dat is reloaded
	static void Load();
};
