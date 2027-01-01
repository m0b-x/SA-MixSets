#pragma once
class CEntity;

/*
	Two calls of the renderer which more than one module needs. There are no features in here: a module puts its function
	into a slot, and takes it out again when it is turned off. Each slot belongs to one module.

	  - 0x554937 in CRenderer::ScanSectorList calls SetupEntityVisibility, for everything on the map that is close enough.
	    It decides if the game draws it, and how. The slots are only for procedural objects.
	  - 0x5558DD in CRenderer::ConstructRenderList calls ScanWorld, which looks for everything visible and fills the lists
	    of the renderer with it. The list of transparent objects is one of them. SkyGfx does that several times per frame,
	    for its reflections.

	Nothing is hooked before a module asks for it. With empty slots, the game does the same as always.
*/
class RendererHooks {
public:
	// These have to be fast, they are called for thousands of objects
	static inline bool (*isReplaced)(const CEntity* object) = nullptr;                 // FarPlants: the game doesn't have to draw it
	static inline int (*setupVisibility)(CEntity* object, float* distance) = nullptr;  // ProcObjects: instead of the one of the game

	// How far away a procedural object is drawn at the moment. Without ProcObjects it is the draw distance of its model
	static inline float (*drawDistance)(const CEntity* object) = nullptr;              // ProcObjects

	// Around ScanWorld, in this order
	static inline void (*beforeScan)() = nullptr;                                      // AlphaList
	static inline void (*addVisible)() = nullptr;                                      // FarPlants: everything else is already in the lists
	static inline void (*afterScan)() = nullptr;                                       // AlphaList: now they are complete

	// False if that isn't possible because of another mod
	static bool HookVisibility();
	static bool HookScan();

	// The one of the game
	static int SetupEntityVisibility(CEntity* entity, float* distance);
};
