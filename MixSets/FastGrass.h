#pragma once

/*
	FastGrass: the grass of plants.dat. The game draws every tuft separately, with SkyGfx even twice. Here up to 32 tufts
	which are next to each other on the same triangle of the ground are one model. Everything else stays: places, sizes,
	colors, fading, and how it is drawn, also by SkyGfx. Only what is outside of the view is left out, the game does that
	just for whole triangles.

	CGrassRenderer::DrawTriPlants (0x5DAD00) goes through the triangles in view. For each one it sets the random seed,
	then the color and texture of the material with the call at 0x5DAED2, and then it draws the tufts in a loop. That call
	is hooked: behind it everything is known. The tufts come from the same random numbers, and the number of tufts for the
	loop is set to 0. The models use the material of the original one, and are drawn in its place by its own atomic.

	Wind: see GrassBatch.h. Tufts which are so close that somebody could see the difference in the strongest wind of this
	weather are still drawn one by one.
	So are the ones around the camera, because the game leaves some of them out (MinGrassDist).

	Creating a model is slow, so they are never thrown away. The one which wasn't drawn for the longest time gets other
	tufts: all models of one kind of grass differ only in the places of their vertices, and those can be replaced without
	building anything again. There is a limit for the time per frame, and for the memory. What has no model yet is drawn
	one by one. But not where only a MaxGrassDist of more than 100 has grass: that would be too slow after a teleport or a
	fast turn, so it appears when its models are ready. The closer ones get theirs first, and without free memory they take
	those of the far ones.

	RenderWare puts models into shared vertex buffers of at least the size at 0x8E2414, 128 KB. To replace the vertices of
	one, Direct3D has to wait until the others in its buffer are drawn. That took 20 times as long, so while a model of
	FastGrass is drawn the size is 1, and it gets a buffer of its own. Unless there is still room in an existing one, then
	RenderWare takes that. It also keeps the buffers of models which were thrown away, for others with the same vertex size.
	That only matters for the limit of the memory if a mod has grass models of different sizes.
*/
class FastGrass {
public:
	// Installs or removes it for the current settings, can be called again
	static void Setup();
};
