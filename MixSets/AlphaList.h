#pragma once

/*
	Transparent objects have to be drawn from far to near. While the game looks for what is visible, it puts them into a
	sorted list, and searches the place of every new one from the start: twice the objects take four times as long. With
	a few thousand bushes in view that is several milliseconds per frame.

	G_FastAlphaSort: they are only collected during that, and sorted once at the end. The order is the same.
	The original list also has only 200 entries, what doesn't fit anymore is drawn too early. Here it grows.
*/
class AlphaList {
public:
	// Installs what the current settings need, can be called again
	static void Setup();
};
