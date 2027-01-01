#pragma once

/*
	Draw distance of the procedural objects: the bushes, rocks, cacti etc. of procobj.dat, which the game scatters
	over the triangles of the ground collision while you move. G_ProcObjDrawDist, in units. Negative = like the original game.

	More draw distance for their models isn't enough, the objects don't exist yet that far away. In the way are:
	  - Collision files are only loaded about 120 units around their area: LoadCollision also asks for the ones in reach.
	  - Triangles are only used within 100 units: ProcessEntity does it instead, with its own distance for objects.
	    Grass uses the same triangles, but has a distance of its own: 100, or up to 170 if it is drawn further than 80.
	    The sea floor stays at 100, unless the camera is under water.
	  - The lists of triangles, map models and objects are short: they grow when they are empty. Open Limit Adjuster
	    makes them longer in the same way, then nothing is left to do here.
	  - Only 200 objects can stand on slopes, the game has few matrices: more are added to its list.
	  - Only 150 dynamic objects can exist, of all kinds. Trees and cacti belong to them, and the far ones would leave none
	    for the ones in front of you: they are buildings until the camera or the player comes close, see UpdateTouchable.
	  - The renderer uses the draw distance of the model: it is replaced for each procedural object while the game reads it.
	    It must not change in the model itself. Copies which are part of the map would become "big buildings", and those
	    have no collision.
	  - The renderer doesn't look for normal models more than 300 units away, and fades them out over the last 20. That is
	    the limit of the setting. Project2DFX raises it, then the setting can be higher too: RendererDistance.

	Drawing them costs more than creating them. That is why each object has its own distance, see DrawDistance: small ones
	end earlier, and there are fewer and fewer in the second half of the setting.

	The game creates no objects within 50 to 80 units of the camera, so they are missing there after a teleport. Here that
	only applies to the ones with collision, and only during missions. They are never created on top of a ped or vehicle.

	Two bugs of the game are fixed on the way. It loses an entry of its object list whenever it can't create an object,
	until none are left: AddObject gives it back. And after loading a savegame, nothing grew where the player was
	before: RemoveAllObjects.

	Which objects there are, with or without the draw distance:
	  - G_ProcObjDensity has a density for each Group of models, 0 = none of them. UpdateLines hides these lines of procobj.dat.
	    The grass of plants.dat isn't made of objects, that one is turned off with NoGrass.
	  - G_ProcObjNaturalPlacement replaces how the game scatters them: see ProcObjPlacement.h. Rocks which would be completely
	    under the ground are left out.
	  - In SA-MP both ignore everything with collision. Other players would still see it, and it has to be at the same place.
	  - Without the draw distance, the game creates the objects with all its limits: Scatter and AddObject only replace where and how many.
*/
class ProcObjects {
public:
	enum Group {
		NO_GROUP = -1,
		GRASS,
		FLOWERS,
		BUSHES,
		CACTI,
		TREES,
		ROCKS,
		SEA_FLOOR
	};
	static constexpr const char* GROUP_OPTIONS[] = { "ProcObjGrass", "ProcObjFlowers", "ProcObjBushes", "ProcObjCacti", "ProcObjTrees", "ProcObjRocks", "ProcObjSeaFloor" };

	// Installs what the current settings need, can be called again
	static void Setup();
};
