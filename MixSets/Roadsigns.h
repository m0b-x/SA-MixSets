#pragma once

/*
	Text of the road signs, which flickers in the original game. It is a separate surface, in most cases 2 to 8 cm
	in front of its board. The board is usually another model than the one with the text, a road.

	G_RoadsignTextPull, against z-fighting:
	  - The game renders the roads first, so the board comes after its text and wins if both have the same depth. The
	    soft edges of the letters also blend with what is behind the sign. Here the texts wait for the boards.
	  - They are moved towards the camera by this percentage of their distance, and scaled to look the same.
	    That is more than the precision of the depth buffer at any distance.

	G_RoadsignMipmaps, against shimmering: a letter has 8x16 pixels and the texture has no mipmaps, so far away pixels
	of it are skipped, others with every movement. Only for signs which are loaded after it was turned on.
*/
class Roadsigns {
public:
	// Installs what the current settings need, can be called again
	static void Setup();
};
