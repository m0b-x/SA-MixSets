#pragma once

/*
	The same picture with far less work: far away procedural objects are drawn as a few large meshes, instead of one by one.
	G_ProcObjMergeDist is the distance where that starts, in units. Negative = off. Only for plants and rocks of procobj.dat,
	and only together with ProcObjDrawDist, otherwise there is nothing that far away.

	The map is divided into patches of 50 x 50 units. The plants of a patch are joined into a mesh, with one part for each
	material. All objects stay in the world and keep their collision, the renderer only skips those which are in a mesh.

	A plant is only skipped while it looks exactly the same in the mesh. Every plant has its own draw distance, and fades out
	behind it. The mesh can't fade, so a plant is drawn by the game again before that starts. For this the plants of a mesh are
	sorted, by their draw distance minus their distance to the center of the patch (the key). From a camera which is D units
	away from the center, all plants with a key of at least D are closer than their draw distance. They are the beginning of
	each part of the mesh, so the mesh never has to change: only the number of triangles that are drawn.

	Meshes are made step by step, about 0.2 ms per frame, the closest patches first. Only the buffers of Direct3D can't be
	made in several steps, so the largest size of a mesh depends on how long this PC needs for them. Until a mesh is finished,
	and whenever something is missing, the plants are drawn by the game: that is slower, but never a gap. A patch gets a new
	mesh when its plants have changed and then stayed the same for a moment. Without that, it is kept as long as somebody
	could see it. None are made inside of buildings and while the camera zooms. The game can remove the models of the plants
	at any time, so all plants of a patch in work are checked at the start of each frame.

	The meshes are normal atomics with materials, textures and pipelines of the original models. So fog, time of day and the
	shaders of SkyGfx are the same, also its wind. Only the small movement that the game itself gives to trees is missing.
	They are instanced once, and the data they are made of isn't kept (rpGEOMETRYNATIVE). They are drawn through the list of
	transparent objects, like most plants.

	SkyGfx mixes the colors of day and night in its shader. Without it, the game does that on the CPU for each model. Then the
	meshes have only the colors of the day or of the night, and nothing is merged while these change (6 to 7 and 20 to 21 o'clock).

	Hooks:
	  - 0x5A3775 in ProcSurfaceInfo_c::AddObject, 0x5A3FE2 in ProcObjectMan_c::ProcessTriangleRemoved and 0x5A32A2 in
	    ProcSurfaceInfo_c::Exit: every procedural object enters and leaves the world through these calls. Also trees and cacti
	    which change between CObject and CBuilding, see ProcObjects. Only buildings are merged.
	  - RendererHooks: isReplaced and addVisible
	Only read:
	  - 0x5D7200 CCustomBuildingDNPipeline::PreRenderUpdate, which SkyGfx turns off with its shader, and 0x8D12C0, how much of
	    the colors is from the night
*/
class FarPlants {
public:
	// Installs what the current settings need, can be called again
	static void Setup();
};
