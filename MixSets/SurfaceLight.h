#pragma once
#include "CVector.h"
#include "RenderWare.h"

/*
	Soft light on walls and ceilings close to a light. Has no features and settings of its own, others add lights to it.

	The point lights of the game don't affect the map, and its light on the ground is only projected downwards. This draws an
	additive texture on every steep triangle of the collision inside of the light, like the game does it on the ground.
	The ground itself is left to CShadows::StoreShadowToBeRendered.

	  - Lights are added for one frame, before the map is drawn. Only the closest to the camera is used.
	  - They are drawn right after the shadows of the game (the call of CShadows::RenderStoredShadows at 0x53E0C8), with the same
	    settings. The game has moved everything a bit closer to the camera there, against z-fighting.
	  - The triangles around a light are copied and used for some time, also by other lights close to it.
	  - The collision is simpler than what is drawn, so the light can be some centimeters away from details like window frames.
	    Glass and fences are left out, their collision is a closed wall.
	  - Boxes of the collision are often larger than what is drawn, for example around a shelf. Their sides are only used if they
	    are as wide as a door and the model is also drawn there. Triangles are only left out if all of a model together are
	    narrow, like trees and lamp posts.
	  - Light doesn't go through a wall. This is checked at the corners and the center of each lit triangle, so shadows are soft
	    and not exact. The ground and floors don't cast shadows: a wall below a gallery can get light through its floor.
*/
class SurfaceLight {
public:
	struct Light {
		CVector source;   // If there is a wall between this and the position, the light is moved in front of the wall
		CVector position;
		float radius;
		float red, green, blue; // 0-255
		RwTexture* texture;     // Bright in the center, black at the border
	};

	// False if it isn't possible because of another mod
	static bool Setup();

	// Only for the current frame
	static void Add(const Light& light);
};
