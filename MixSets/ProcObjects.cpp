#include "ProcObjects.h"
#include "MixSets.h"
#include "GamePatch.h"
#include "CCamera.h"
#include "CColStore.h"
#include "CGame.h"
#include "CMatrixLink.h"
#include "CModelInfo.h"
#include "CObject.h"
#include "CPlantMgr.h"
#include "CPools.h"
#include "CRenderer.h"
#include "CStreaming.h"
#include "CTheScripts.h"
#include "CWeather.h"
#include "CWorld.h"
#include <game_sa\common.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>
#include <vector>

namespace {
	constexpr float GRASS_DISTANCE = 100.0f;  // Of the original game, for grass and for objects
	constexpr float FADE_DISTANCE = 20.0f;    // Objects are still visible this far behind their draw distance
	constexpr float KEEP_DISTANCE = 10.0f;    // Triangles are removed this much later, so they don't come and go at the border
	constexpr float COL_AREA_MARGIN = 120.0f; // The game has already added this to the areas of the collision files
	constexpr float FULL_DENSITY = 0.5f;      // Up to this part of the draw distance. Behind that there are fewer and fewer objects
	constexpr float VISIBLE_RADII = 200.0f;   // Objects aren't drawn further away than this many times their radius
	constexpr float TOUCH_DISTANCE = 30.0f;   // Trees and cacti can be knocked over at least up to here
	constexpr int MAX_TOUCHABLE = 120;        // The game allows 150, together with the lost parts of vehicles and others
	constexpr int ALL_TRIANGLES = 0xFAFAFAFA; // Instead of every 8th

	// ---- Structures of the game which aren't in the SDK

	struct ProcObjectItem {
		ProcObjectItem* prev;
		ProcObjectItem* next;
		CEntity* object;
		CPlantLocTri* triangle;
		bool hasMatrix;
	};
	static_assert(sizeof(ProcObjectItem) == 0x14);

	struct ProcObjectList {
		ProcObjectItem* head;
		ProcObjectItem* tail;
		int count;
	};

	// A line of procobj.dat
	struct ProcSurfaceInfo {
		unsigned char surface;
		char pad1[3];
		int model;
		char pad2[8];
		float minDistanceSquared;
		char pad3[0x20];
		bool align;
		char pad4[7];
		ProcObjectList objects;
	};
	static_assert(offsetof(ProcSurfaceInfo, minDistanceSquared) == 0x10 && offsetof(ProcSurfaceInfo, align) == 0x34);
	static_assert(offsetof(ProcSurfaceInfo, objects) == 0x3C && sizeof(ProcSurfaceInfo) == 0x48);

	// Parts of a collision model, stored in front of its triangles
	struct FaceGroup {
		CVector min, max;
		unsigned short first, last;
	};
	static_assert(sizeof(FaceGroup) == 0x1C);

	int& numMatrices = *reinterpret_cast<int*>(0xBB7CB0);
	uint16_t& numTempObjects = *reinterpret_cast<uint16_t*>(0xBB4A70);
	CPool<CPtrNodeSingleLink>*& ptrNodeSinglePool = *reinterpret_cast<CPool<CPtrNodeSingleLink>**>(0xB74484); // Declared in CPools, but missing in its .cpp
	const int& numSurfaceInfos = *reinterpret_cast<const int*>(0xBB7CB4);
	ProcSurfaceInfo* const surfaceInfos = reinterpret_cast<ProcSurfaceInfo*>(0xBB7CB8);
	ProcObjectList& unusedObjects = *reinterpret_cast<ProcObjectList*>(0xBBC8B8);

	CPlantLocTri*& unusedTriangles = *reinterpret_cast<CPlantLocTri**>(0xC03984);
	CPlantLocTri** const usedTriangles = reinterpret_cast<CPlantLocTri**>(0xC03988); // 4 lists, for the kinds of grass
	CPlantColEntEntry*& unusedEntities = *reinterpret_cast<CPlantColEntEntry**>(0xC03998);
	constexpr int OBJECTS_ONLY = 3; // Triangles without grass are in the last list

	CMatrixLink* const matrixLists = reinterpret_cast<CMatrixLink*>(0xB74288); // Head and tail of: dynamic, static, free
	CMatrixLink& freeMatricesHead = matrixLists[4];
	CMatrixLink& freeMatricesTail = matrixLists[5];

	// ---- Original functions

	using ExitFunction = void(__thiscall*)(void*);
	using UpdateFunction = bool(__cdecl*)(const CVector*);
	using ProcessEntityFunction = bool(__cdecl*)(CPlantColEntEntry*, const CVector*, int);
	using AddObjectFunction = ProcObjectItem*(__thiscall*)(ProcSurfaceInfo*, CVector, CVector, int);
	using LoadCollisionFunction = void(__cdecl*)(CVector, int);
	using VisibilityFunction = int(__cdecl*)(CEntity*, float*);
	using FadeFunction = int(__cdecl*)(CBaseModelInfo*, CEntity*, float);

	ExitFunction originalExit;
	UpdateFunction originalUpdate;
	ProcessEntityFunction originalProcessEntity;
	AddObjectFunction originalAddObject;
	LoadCollisionFunction originalLoadCollision;
	VisibilityFunction originalVisibility;
	FadeFunction originalFade;

	float DistanceSquared(const CVector& a, const CVector& b) {
		const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
		return x * x + y * y + z * z;
	}

	// ---- Settings

	bool IsEnabled() {
		return MixSets::G_ProcObjDrawDist >= 0.0f;
	}

	float availableDistance = 1.0f; // Part of the setting, less if there are too many objects
	float drawDistance, nearDistance;
	float objectDistance;
	float searchDistance, searchDistanceSquared; // To the map models with the triangles for the objects
	float zoom; // Of the camera or a sniper rifle, 1 = none

	// The renderer ignores normal models which are further away. 300 units, Project2DFX makes it more
	float RendererDistance() {
		constexpr uintptr_t COMPARE = 0x5545E6; // fcomp dword ptr [...], in CRenderer::SetupEntityVisibility
		return injector::ReadMemory<uint16_t>(COMPARE, true) == 0x1DD8 ? **reinterpret_cast<const float* const*>(COMPARE + 2) : 300.0f;
	}

	// Pebbles are only a few pixels large that far away
	float DrawDistance(const CBaseModelInfo* model) {
		const CColModel* const collision = model->m_pColModel;
		return collision ? std::clamp(collision->m_boundSphere.m_fRadius * VISIBLE_RADII, nearDistance, drawDistance) : drawDistance;
	}

	// Every object has its own distance, always the same one. Together they become fewer and fewer, instead of ending at a line
	float DrawDistance(const CBaseModelInfo* model, const CEntity* entity) {
		const CVector& position = entity->GetPosition();
		const float random = (std::bit_cast<uint32_t>(position.x + position.y) * 0x9E3779B1u >> 24) / 255.0f;
		return std::clamp(DrawDistance(model) * (FULL_DENSITY + (1.0f - FULL_DENSITY) * random) * zoom, nearDistance, drawDistance);
	}

	// Objects have to exist before they can be seen
	float CreationDistance(float distance) {
		return (std::max)(distance + FADE_DISTANCE + 5.0f, GRASS_DISTANCE);
	}

	struct Surface {
		bool plants;
		bool objects;
		bool underwater;
		bool touchable; // Has objects which can be knocked over
		bool modelsLoaded;
		float objectDistance; // 0 = procobj.dat has nothing for it
	};
	Surface surfaces[256];

	void ReadSurfaces() {
		for (int i = 0; i < 256; ++i) {
			surfaces[i].plants = plugin::CallMethodAndReturn<bool, 0x55E9D0>(0xB79538, i);
			surfaces[i].objects = plugin::CallMethodAndReturn<bool, 0x55E9F0>(0xB79538, i);
			surfaces[i].underwater = plugin::CallMethodAndReturn<bool, 0x55E710>(0xB79538, i);
		}
	}

	CBaseModelInfo* GetModel(int index) {
		return CModelInfo::ms_modelInfoPtrs[index];
	}

	void UpdateSurfaces() {
		for (Surface& surface : surfaces) {
			surface.touchable = false;
			surface.modelsLoaded = true;
			surface.objectDistance = 0.0f;
		}
		for (int i = 0; i < numSurfaceInfos; ++i) {
			Surface& surface = surfaces[surfaceInfos[i].surface];
			const CBaseModelInfo* const model = GetModel(surfaceInfos[i].model);
			// From above the water, objects on the sea floor can't be seen far away
			const bool isHidden = surface.underwater && CWeather::UnderWaterness <= 0.0f;
			surface.touchable = surface.touchable || model->m_nObjectInfoIndex != -1;
			surface.modelsLoaded = surface.modelsLoaded && model->m_pRwObject;
			surface.objectDistance = (std::max)(surface.objectDistance, isHidden ? GRASS_DISTANCE : CreationDistance(DrawDistance(model)));
		}
	}

	void UpdateDistances() {
		drawDistance = (std::min)(MixSets::G_ProcObjDrawDist, RendererDistance() - FADE_DISTANCE);
		nearDistance = (std::min)(drawDistance, GRASS_DISTANCE);
		drawDistance = (std::max)(drawDistance * availableDistance, nearDistance);
		objectDistance = CreationDistance(drawDistance);
		searchDistance = (std::max)(objectDistance + 40.0f, 340.0f); // The camera moves until the next search
		searchDistanceSquared = searchDistance * searchDistance;
		zoom = (std::max)(TheCamera.m_fLODDistMultiplier / CRenderer::ms_lodDistScale, 1.0f);
	}

	// Without a limit adjuster the lists of the renderer and the streaming are short too
	int MaxObjects() {
		return MixSets::bOLA ? 16384 : 1024;
	}

	constexpr int ORIGINAL_OBJECTS = 512;
	constexpr int MAX_MATRICES = 8192;

	// ---- Lists. Added memory is never freed, the game keeps it in its lists until it exits

	template<class T>
	T* AllocateZeroed(int count) {
		return static_cast<T*>(calloc(count, sizeof(T)));
	}

	bool EnsureUnusedTriangle() {
		static int added = 0;
		constexpr int CHUNK = 256;
		if (unusedTriangles)
			return true;
		if (added >= 16384)
			return false;
		auto* triangles = AllocateZeroed<CPlantLocTri>(CHUNK);
		if (!triangles)
			return false;
		added += CHUNK;
		for (int i = 0; i < CHUNK; ++i) {
			triangles[i].m_pNextTri = unusedTriangles;
			if (unusedTriangles)
				unusedTriangles->m_pPrevTri = &triangles[i];
			unusedTriangles = &triangles[i];
		}
		return true;
	}

	// The game searches for map models every 32 frames and stops when the list is empty
	void EnsureUnusedEntities() {
		static int added = 0;
		constexpr int CHUNK = 64;
		int available = 0;
		for (const auto* entry = unusedEntities; entry && available < CHUNK; entry = entry->m_pNextEntry)
			++available;
		if (available >= CHUNK || added >= 1024)
			return;
		auto* entries = AllocateZeroed<CPlantColEntEntry>(CHUNK);
		if (!entries)
			return;
		added += CHUNK;
		for (int i = 0; i < CHUNK; ++i) {
			entries[i].m_pNextEntry = unusedEntities;
			if (unusedEntities)
				unusedEntities->m_pPrevEntry = &entries[i];
			unusedEntities = &entries[i];
		}
	}

	void AddUnusedObject(ProcObjectItem* item) {
		plugin::CallMethod<0x4A8DF0>(&unusedObjects, item);
	}

	constexpr int OBJECT_CHUNK = 256;
	std::vector<ProcObjectItem*> addedObjects;

	void AddUnusedObjects(ProcObjectItem* items) {
		for (int i = 0; i < OBJECT_CHUNK; ++i)
			AddUnusedObject(&items[i]);
	}

	// The object budget is what limits it
	bool EnsureUnusedObject() {
		if (unusedObjects.head)
			return true;
		auto* items = AllocateZeroed<ProcObjectItem>(OBJECT_CHUNK);
		if (!items)
			return false;
		addedObjects.push_back(items);
		AddUnusedObjects(items);
		return true;
	}

	// If none is free, the game takes the matrix of another object
	bool EnsureFreeMatrices() {
		static int added = 0;
		constexpr int CHUNK = 256, MIN_FREE = 64;
		if (numMatrices >= MAX_MATRICES)
			return false;
		int available = 0;
		for (const auto* link = freeMatricesHead.m_pNext; link != &freeMatricesTail && available < MIN_FREE; link = link->m_pNext)
			++available;
		if (available >= MIN_FREE)
			return true;
		if (added >= MAX_MATRICES)
			return false;
		auto* links = AllocateZeroed<CMatrixLink>(CHUNK);
		if (!links)
			return false;
		added += CHUNK;
		for (int i = 0; i < CHUNK; ++i) {
			CMatrixLink* link = &links[i];
			link->m_pPrev = &freeMatricesHead;
			link->m_pNext = freeMatricesHead.m_pNext;
			link->m_pNext->m_pPrev = link;
			freeMatricesHead.m_pNext = link;
		}
		return true;
	}

	// ---- Objects

	int objectBudget = 0; // How many can still be created in this frame

	// The map needs the same pools, it has to get what it wants
	int freePoolSlots = 0;

	// Like GetNoOfFreeSpaces, but fast enough for the pools of a limit adjuster
	template<class Pool>
	int CountFreeSlots(const Pool* pool) {
		const auto* flags = reinterpret_cast<const uint8_t*>(pool->m_byteMap);
		int numFree = 0;
		for (int i = 0; i < pool->m_nSize; ++i)
			numFree += flags[i] >> 7;
		return numFree;
	}

	void CountFreePoolSlots() {
		static int framesLeft = 0;
		if (--framesLeft < 0) {
			framesLeft = 30;
			freePoolSlots = (std::min)(CountFreeSlots(CPools::ms_pBuildingPool) - 1000, (CountFreeSlots(ptrNodeSinglePool) - 5000) / 4);
		}
	}

	void UpdateObjectBudget() {
		int used = 0;
		for (int i = 0; i < numSurfaceInfos; ++i)
			used += surfaceInfos[i].objects.count;
		CountFreePoolSlots();
		objectBudget = (std::max)((std::min)(MaxObjects() - used, freePoolSlots), ORIGINAL_OBJECTS - used);

		// Better a shorter distance than holes close to the camera
		if (objectBudget < MaxObjects() / 8)
			availableDistance = (std::max)(availableDistance - 0.002f, 0.0f);
		else if (objectBudget > MaxObjects() / 4)
			availableDistance = (std::min)(availableDistance + 0.001f, 1.0f);
	}

	bool IsSolid(const ProcSurfaceInfo& info) {
		const CColModel* const collision = GetModel(info.model)->m_pColModel;
		return collision && collision->m_pColData;
	}

	// Nobody should get stuck in an object which appears close to the camera
	bool IsOccupied(const CVector& position, float radius) {
		return DistanceSquared(position, TheCamera.GetPosition()) < GRASS_DISTANCE * GRASS_DISTANCE
			&& CWorld::TestSphereAgainstWorld(position, radius + 2.0f, nullptr, false, true, true, false, false, false);
	}

	bool isTouchable = false;   // What is created now can be knocked over
	bool isReplacement = false; // The same objects have been there before
	bool checksPlace = true;

	// What happened to the objects of this triangle
	bool wasOccupied = false; // Somebody was in the way
	bool wasLimited = false;  // There were too many which can be knocked over
	bool wasFull = false;

	ProcObjectItem* CreateObject(ProcSurfaceInfo* info, const CVector& position, const CVector& normal, int lighting) {
		CBaseModelInfo* const model = GetModel(info->model);
		const short objectInfo = model->m_nObjectInfoIndex;
		const bool isLimited = numTempObjects >= MAX_TOUCHABLE;
		if (isTouchable && isLimited && objectInfo != -1)
			wasLimited = true;
		if (!isTouchable || isLimited)
			model->m_nObjectInfoIndex = -1; // Then the game creates a building
		ProcObjectItem* const added = originalAddObject(info, position, normal, lighting);
		model->m_nObjectInfoIndex = objectInfo;
		return added;
	}

	// The places of the next objects depend on how many random numbers this one uses
	ProcObjectItem* SkipObject() {
		const auto random = reinterpret_cast<int(__cdecl*)()>(injector::GetBranchDestination(0x5A3476, true).as_int()); // SkyGfx has its own
		for (int i = 0; random && i < 4; ++i)
			random();
		return nullptr;
	}

	ProcObjectItem* __fastcall AddObject(ProcSurfaceInfo* info, void*, CVector position, CVector normal, int lighting) {
		if (!IsEnabled())
			return originalAddObject(info, position, normal, lighting);

		if ((objectBudget <= 0 && !isReplacement) || !EnsureUnusedObject()) {
			wasFull = true;
			return nullptr;
		}
		if (info->align && normal.z < 0.95f && !EnsureFreeMatrices())
			return SkipObject();
		if (IsSolid(*info) && checksPlace && IsOccupied(position, GetModel(info->model)->m_pColModel->m_boundSphere.m_fRadius)) {
			wasOccupied = true;
			return SkipObject();
		}

		ProcObjectItem* const item = unusedObjects.head;
		ProcObjectItem* const added = CreateObject(info, position, normal, lighting);
		if (!added) {
			if (unusedObjects.head != item)
				AddUnusedObject(item);
			return nullptr;
		}

		--objectBudget;
		--freePoolSlots;
		// If it gets a new RenderWare object later, that isn't scaled anymore
		if (added->object->m_nType == ENTITY_TYPE_BUILDING)
			added->object->bStreamingDontDelete = true;
		return added;
	}

	void RequestModels(int surface) {
		for (int i = 0; i < numSurfaceInfos; ++i) {
			if (surfaceInfos[i].surface == surface && !GetModel(surfaceInfos[i].model)->m_pRwObject)
				CStreaming::RequestModel(surfaceInfos[i].model, 0);
		}
	}

	void RemoveObjects(CPlantLocTri* triangle) {
		const int unused = unusedObjects.count;
		plugin::CallMethod<0x5A3F70>(0xBB7CB0, triangle);
		objectBudget += unusedObjects.count - unused;
		triangle->m_createdObjects = false;
	}

	bool IsFarEnoughForSolids(const CPlantLocTri* triangle, const CVector& camera) {
		const float distance = DistanceSquared((triangle->m_V1 + triangle->m_V2 + triangle->m_V3) * (1.0f / 3.0f), camera);
		return std::all_of(surfaceInfos, surfaceInfos + numSurfaceInfos, [&](const ProcSurfaceInfo& info) {
			return info.surface != triangle->m_nSurfaceType || distance >= info.minDistanceSquared || !IsSolid(info);
		});
	}

	bool isOnMission = false;
	CVector player;

	// Bits of m_pad, the game doesn't use it
	enum {
		SOLIDS_MISSING = 1,
		NOT_TOUCHABLE = 2,
		LIMITED = 4,
		OCCUPIED = 8,
	};

	// Including everything on the triangle. Usually the player is close to the camera, but not always
	bool IsInTouch(const CPlantLocTri* triangle, const CVector& camera, float reach) {
		const CVector center = (triangle->m_V1 + triangle->m_V2 + triangle->m_V3) * (1.0f / 3.0f);
		const float radius = std::sqrt((std::max)({ DistanceSquared(center, triangle->m_V1), DistanceSquared(center, triangle->m_V2), DistanceSquared(center, triangle->m_V3) }));
		return (std::min)(DistanceSquared(center, camera), DistanceSquared(center, player)) < (radius + reach) * (radius + reach);
	}

	bool HasDamagedObject(const CPlantLocTri* triangle) {
		for (int i = 0; i < numSurfaceInfos; ++i) {
			if (surfaceInfos[i].surface != triangle->m_nSurfaceType || GetModel(surfaceInfos[i].model)->m_nObjectInfoIndex == -1)
				continue;
			for (const ProcObjectItem* item = surfaceInfos[i].objects.head; item; item = item->next) {
				if (item->triangle != triangle || item->object->m_nType != ENTITY_TYPE_OBJECT)
					continue;
				const auto* const object = static_cast<const CObject*>(item->object);
				const bool isTilted = !item->hasMatrix && object->m_matrix && object->m_matrix->at.z < 0.99f; // With one it stands on a slope
				if (!object->bIsStatic || object->m_fHealth < 1000.0f || isTilted)
					return true;
			}
		}
		return false;
	}

	// The game creates nothing close to the camera, so everything around is bare after a teleport. Here that only applies to solid
	// objects during missions, their scripts could rely on it
	void AddObjects(CPlantLocTri* triangle, float distanceSquared, const CVector& camera) {
		const bool isFar = distanceSquared > GRASS_DISTANCE * GRASS_DISTANCE;
		if (isFar && !isReplacement && objectBudget < MaxObjects() / 8)
			return; // The rest is for the triangles which are close

		const bool addPlain = !triangle->m_createdObjects;
		const bool addSolid = isFar || !isOnMission || isReplacement || IsFarEnoughForSolids(triangle, camera);
		if (!addPlain && !addSolid)
			return;
		// Without its model an object is created too, but it never gets its random scale
		if (!surfaces[triangle->m_nSurfaceType].modelsLoaded) {
			RequestModels(triangle->m_nSurfaceType);
			return;
		}

		isTouchable = IsInTouch(triangle, camera, TOUCH_DISTANCE);
		checksPlace = !isReplacement || triangle->m_pad & OCCUPIED;
		wasOccupied = wasLimited = wasFull = false;
		for (int i = 0; i < numSurfaceInfos; ++i) {
			ProcSurfaceInfo& info = surfaceInfos[i];
			if (info.surface != triangle->m_nSurfaceType || !(IsSolid(info) ? addSolid : addPlain))
				continue;
			const float minDistanceSquared = std::exchange(info.minDistanceSquared, 0.0f);
			if (plugin::CallMethodAndReturn<int, 0x5A3850>(&info, triangle) > 0)
				triangle->m_createdObjects = true;
			info.minDistanceSquared = minDistanceSquared;
		}
		if (wasFull) {
			RemoveObjects(triangle); // All or nothing, the rest would never be added
			return;
		}
		// Don't try it again, it would appear next to the ped or vehicle as soon as that moves
		if (wasOccupied)
			triangle->m_createdObjects = true;
		triangle->m_pad = (addSolid ? 0 : SOLIDS_MISSING) | (isTouchable ? 0 : NOT_TOUCHABLE) | (wasLimited ? LIMITED : 0) | (wasOccupied ? OCCUPIED : 0);
	}

	// Trees and cacti are dynamic objects, and the game only allows 150 of all kinds. Far away they are buildings instead.
	// The positions and rotations depend on the triangle, so they are the same again
	void UpdateTouchable(CPlantLocTri* triangle, float distanceSquared, const CVector& camera) {
		const Surface& surface = surfaces[triangle->m_nSurfaceType];
		if (!surface.touchable || !surface.modelsLoaded || !triangle->m_createdObjects || triangle->m_pad & SOLIDS_MISSING)
			return;
		const bool wasTouchable = !(triangle->m_pad & NOT_TOUCHABLE);
		const bool isInTouch = IsInTouch(triangle, camera, wasTouchable ? TOUCH_DISTANCE + KEEP_DISTANCE : TOUCH_DISTANCE);
		const bool hasRoomAgain = isInTouch && triangle->m_pad & LIMITED && numTempObjects < MAX_TOUCHABLE;
		if (isInTouch == wasTouchable && !hasRoomAgain)
			return;
		// What was knocked over stays like that, as long as in the original game
		if (wasTouchable && distanceSquared < GRASS_DISTANCE * GRASS_DISTANCE && HasDamagedObject(triangle))
			return;

		RemoveObjects(triangle);
		isReplacement = true;
		AddObjects(triangle, distanceSquared, camera);
		isReplacement = false;
	}

	// ---- Triangles

	void ReleaseTriangle(CPlantLocTri* triangle) {
		plugin::CallMethod<0x5DB6D0>(triangle);
	}

	bool AddTriangle(CPlantLocTri* triangle, const CVector(&v)[3], int surface, int lighting, bool plants, bool objects) {
		return plugin::CallMethodAndReturn<CPlantLocTri*, 0x5DC290>(triangle, &v[0], &v[1], &v[2], surface, lighting, int(plants), int(objects)) != nullptr;
	}

	void MoveTriangle(CPlantLocTri*& from, CPlantLocTri*& to, CPlantLocTri* triangle) {
		plugin::Call<0x5DB590>(&from, &to, triangle);
	}

	// Triangles which were too far away for grass get it when they are close, without touching their objects
	void AddPlants(CPlantLocTri* triangle) {
		const bool createdObjects = triangle->m_createdObjects;
		const auto state = triangle->m_pad;
		const CVector v[3] = { triangle->m_V1, triangle->m_V2, triangle->m_V3 };
		MoveTriangle(usedTriangles[OBJECTS_ONLY], unusedTriangles, triangle);
		AddTriangle(triangle, v, triangle->m_nSurfaceType, triangle->m_nLighting, true, true);
		triangle->m_createdObjects = createdObjects;
		triangle->m_pad = state;
	}

	void RemovePlants(CPlantLocTri* triangle) {
		const auto* properties = plugin::CallAndReturn<CPlantSurfProp*, 0x6F9DE0>(int(triangle->m_nSurfaceType));
		MoveTriangle(usedTriangles[properties->m_nPlantSlotID], usedTriangles[OBJECTS_ONLY], triangle);
		triangle->m_createsPlants = false;
		std::fill(std::begin(triangle->m_nMaxNumPlants), std::end(triangle->m_nMaxNumPlants), uint16_t(0));
	}

	// To the closest corner, middle of an edge or center, like the game does it
	float TriangleDistanceSquared(const CVector& a, const CVector& b, const CVector& c, const CVector& camera) {
		return (std::min)({
			DistanceSquared(a, camera), DistanceSquared(b, camera), DistanceSquared(c, camera),
			DistanceSquared((a + b) * 0.5f, camera), DistanceSquared((a + c) * 0.5f, camera), DistanceSquared((b + c) * 0.5f, camera),
			DistanceSquared((a + b + c) * (1.0f / 3.0f), camera)
		});
	}

	// Most map models have no matrix. The game would create one, but it doesn't have enough for all of them
	class EntityTransform {
	public:
		explicit EntityTransform(const CEntity* entity) : matrix(entity->m_matrix), position(entity->GetPosition()) {
			if (!matrix) {
				cosine = std::cos(entity->m_placement.m_fHeading);
				sine = std::sin(entity->m_placement.m_fHeading);
			}
		}

		CVector operator()(const CVector& p) const {
			if (matrix)
				return matrix->right * p.x + matrix->up * p.y + matrix->at * p.z + position;
			return { position.x + cosine * p.x - sine * p.y, position.y + sine * p.x + cosine * p.y, position.z + p.z };
		}

	private:
		const CMatrixLink* matrix;
		CVector position;
		float cosine = 1.0f, sine = 0.0f;
	};

	bool IsInTurn(int triangle, int turn) {
		return turn == ALL_TRIANGLES || turn == (triangle & 7);
	}

	void UpdateTriangles(CPlantColEntEntry* entry, const CVector& camera, int turn) {
		const float keepPlants = GRASS_DISTANCE + KEEP_DISTANCE;

		for (int i = turn == ALL_TRIANGLES ? 0 : turn; i < entry->m_nNumTris; i += turn == ALL_TRIANGLES ? 1 : 8) {
			CPlantLocTri*& triangle = entry->m_LocTriArray[i];
			if (!triangle)
				continue;

			const float distance = TriangleDistanceSquared(triangle->m_V1, triangle->m_V2, triangle->m_V3, camera);
			bool keep;
			if (triangle->m_createsObjects) {
				const float keepObjects = surfaces[triangle->m_nSurfaceType].objectDistance + KEEP_DISTANCE;
				if (triangle->m_createsPlants) {
					if (distance >= keepPlants * keepPlants)
						RemovePlants(triangle);
				}
				else if (distance < GRASS_DISTANCE * GRASS_DISTANCE && surfaces[triangle->m_nSurfaceType].plants)
					AddPlants(triangle);

				keep = distance < keepObjects * keepObjects;
				if (keep && (!triangle->m_createdObjects || triangle->m_pad & SOLIDS_MISSING))
					AddObjects(triangle, distance, camera);
				else if (keep)
					UpdateTouchable(triangle, distance, camera);
				keep = keep && (triangle->m_createdObjects || triangle->m_createsPlants);
			}
			else
				keep = distance < keepPlants * keepPlants;

			if (!keep) {
				ReleaseTriangle(triangle);
				triangle = nullptr;
			}
		}
	}

	void AddTriangles(CPlantColEntEntry* entry, CCollisionData* collision, const EntityTransform& transform, const CVector& camera, int turn, int first, int last) {
		for (int i = first; i <= last; ++i) {
			if (!IsInTurn(i, turn) || entry->m_LocTriArray[i])
				continue;

			const CColTriangle& source = collision->m_pTriangles[i];
			const int surface = source.m_nMaterial;
			const float reach = surfaces[surface].objectDistance;
			bool plants = surfaces[surface].plants;
			bool objects = surfaces[surface].objects && reach > 0.0f;
			if (!plants && !objects)
				continue;

			CVector v[3];
			collision->GetTrianglePoint(v[0], source.m_nVertA);
			collision->GetTrianglePoint(v[1], source.m_nVertB);
			collision->GetTrianglePoint(v[2], source.m_nVertC);
			for (CVector& vertex : v)
				vertex = transform(vertex);

			const float distance = TriangleDistanceSquared(v[0], v[1], v[2], camera);
			plants = plants && distance < GRASS_DISTANCE * GRASS_DISTANCE;
			objects = objects && distance < reach * reach;
			if (!plants && !objects)
				continue;

			if (!EnsureUnusedTriangle())
				return;
			CPlantLocTri* const triangle = unusedTriangles;
			if (!AddTriangle(triangle, v, surface, source.m_nLight, plants, objects))
				continue;

			if (triangle->m_createsObjects) {
				AddObjects(triangle, distance, camera);
				if (!triangle->m_createdObjects && !triangle->m_createsPlants) {
					ReleaseTriangle(triangle);
					continue;
				}
			}
			entry->m_LocTriArray[i] = triangle;
		}
	}

	bool IsInReach(const FaceGroup& group, const EntityTransform& transform, const CVector& camera, float reach) {
		const CVector center = transform((group.min + group.max) * 0.5f);
		const float radius = (group.max - group.min).Magnitude() * 0.5f + reach;
		return DistanceSquared(center, camera) < radius * radius;
	}

	// CPlantMgr::_ProcessEntryCollisionDataSections, for each map model with grass or objects
	bool __cdecl ProcessEntity(CPlantColEntEntry* entry, const CVector* camera, int turn) {
		if (!IsEnabled())
			return originalProcessEntity(entry, camera, turn);
		if (!entry->m_pEntity || !entry->m_LocTriArray)
			return false;

		// Also if the collision isn't loaded anymore, otherwise they would stay forever
		UpdateTriangles(entry, *camera, turn);

		CColModel* const model = entry->m_pEntity->GetColModel();
		CCollisionData* const collision = model ? model->m_pColData : nullptr;
		if (!collision || collision->m_nNumTriangles != entry->m_nNumTris)
			return false;

		const EntityTransform transform(entry->m_pEntity);
		const bool hasFaceGroups = reinterpret_cast<const unsigned char*>(collision)[7] & 2;
		if (!hasFaceGroups) {
			AddTriangles(entry, collision, transform, *camera, turn, 0, entry->m_nNumTris - 1);
			return true;
		}

		const auto* end = reinterpret_cast<const char*>(collision->m_pTriangles) - sizeof(int);
		const int numGroups = *reinterpret_cast<const int*>(end);
		const auto* groups = reinterpret_cast<const FaceGroup*>(end);
		for (int i = 1; i <= numGroups; ++i) {
			const FaceGroup& group = groups[-i];
			if (IsInReach(group, transform, *camera, objectDistance))
				AddTriangles(entry, collision, transform, *camera, turn, group.first, group.last);
		}
		return true;
	}

	// CPlantMgr::Update, once per frame
	bool __cdecl Update(const CVector* camera) {
		if (IsEnabled()) {
			UpdateDistances();
			UpdateSurfaces();
			EnsureUnusedEntities();
			UpdateObjectBudget();
			isOnMission = CTheScripts::IsPlayerOnAMission();
			player = FindPlayerCoors(-1);
		}
		return originalUpdate(camera);
	}

	// The game has created what is there while the option was off. It doesn't know our bits of m_pad, they can be from anything
	void StartAgain() {
		for (int list = 0; list <= OBJECTS_ONLY; ++list) {
			for (CPlantLocTri* triangle = usedTriangles[list]; triangle; triangle = triangle->m_pNextTri) {
				if (triangle->m_createdObjects)
					RemoveObjects(triangle);
				triangle->m_pad = 0;
			}
		}
	}

	// ProcObjectMan_c::Exit, before a savegame is loaded or a new game starts. It deletes the objects, but the triangles and the
	// counter of the game don't know that: nothing would grow there until the player has been far away
	void __fastcall RemoveAllObjects(void* manager) {
		for (int i = 0; i < numSurfaceInfos; ++i) {
			for (const ProcObjectItem* item = surfaceInfos[i].objects.head; item; item = item->next)
				numTempObjects -= item->object->m_nType == ENTITY_TYPE_OBJECT;
		}
		originalExit(manager);
		for (ProcObjectItem* items : addedObjects)
			AddUnusedObjects(items); // The game only adds its own ones again
		for (int list = 0; list <= OBJECTS_ONLY; ++list) {
			for (CPlantLocTri* triangle = usedTriangles[list]; triangle; triangle = triangle->m_pNextTri)
				triangle->m_createdObjects = false;
		}
	}

	// ---- Collision

	// CColStore::LoadCollision, once per frame. It loads what is marked as required, and removes the rest
	void __cdecl LoadCollision(CVector position, int ignorePlayerVehicle) {
		const float reach = IsEnabled() ? objectDistance - COL_AREA_MARGIN : 0.0f;
		if (reach > 0.0f && CGame::currArea == 0) {
			CColPool* const pool = CColStore::ms_pColPool;
			for (int i = 1; i < pool->m_nSize; ++i) {
				ColDef* const file = pool->GetAt(i);
				if (!file || file->m_bInterior)
					continue;
				const CRect& area = file->m_Area;
				const auto [minY, maxY] = std::minmax(area.top, area.bottom);
				if (position.x > area.left - reach && position.x < area.right + reach && position.y > minY - reach && position.y < maxY + reach)
					file->m_bCollisionIsRequired = true;
			}
		}
		originalLoadCollision(position, ignorePlayerVehicle);
	}

	// ---- Rendering

	// Replaces the draw distance of the model while the game reads it for this object
	class DrawDistanceOverride {
	public:
		DrawDistanceOverride(CBaseModelInfo* model, float distance) : model(model), original(model->m_fDrawDistance) {
			model->m_fDrawDistance = distance / TheCamera.m_fLODDistMultiplier;
		}
		~DrawDistanceOverride() { model->m_fDrawDistance = original; }
		DrawDistanceOverride(const DrawDistanceOverride&) = delete;
		DrawDistanceOverride& operator=(const DrawDistanceOverride&) = delete;

	private:
		CBaseModelInfo* const model;
		const float original;
	};

	// The original list has 1000 entries, and the game writes behind its end
	bool HasRoomForMore() {
		return MixSets::bOLA || CRenderer::ms_nNoOfVisibleEntities < 700;
	}

	// CRenderer::SetupEntityVisibility
	int __cdecl SetupVisibility(CEntity* entity, float* distance) {
		if (!entity->bIsProcObject || !IsEnabled() || !HasRoomForMore())
			return originalVisibility(entity, distance);
		CBaseModelInfo* const model = GetModel(entity->m_nModelIndex);
		const float ownDistance = DrawDistance(model, entity), end = ownDistance + FADE_DISTANCE;
		if (DistanceSquared(entity->GetPosition(), CRenderer::ms_vecCameraPosition) >= end * end)
			return 0; // Invisible. The game finds that out too, but not as fast
		const DrawDistanceOverride override(model, ownDistance);
		return originalVisibility(entity, distance);
	}

	// CVisibilityPlugins::CalculateFadingAtomicAlpha
	int __cdecl CalculateFade(CBaseModelInfo* model, CEntity* entity, float distance) {
		if (!entity->bIsProcObject || !IsEnabled())
			return originalFade(model, entity, distance);
		const DrawDistanceOverride override(model, DrawDistance(model, entity));
		return originalFade(model, entity, distance);
	}

	// ---- Setup

	bool AreCalls(std::initializer_list<uintptr_t> addresses) {
		return std::ranges::all_of(addresses, [](uintptr_t address) { return injector::ReadMemory<uint8_t>(address, true) == 0xE8; });
	}

	std::vector<uint8_t> AddressBytes(uintptr_t address) {
		const auto* bytes = reinterpret_cast<const uint8_t*>(&address);
		return { bytes, bytes + sizeof(address) };
	}

	// The instruction reads our number instead of a constant of the game
	GamePatch::Change ReplaceConstant(uintptr_t instruction, uintptr_t constant, const float& number) {
		return { instruction + 2, AddressBytes(constant), AddressBytes(reinterpret_cast<uintptr_t>(&number)) };
	}

	template<class Original, class Replacement>
	void RedirectCall(uintptr_t address, Original& original, Replacement replacement) {
		original = reinterpret_cast<Original>(injector::MakeCALL(address, replacement, true).as_int());
	}
}

void ProcObjects::Setup() {
	// cmp numMatrices, 200. AddObject has its own limit
	static GamePatch noMatrixLimit("ProcObjDrawDist", {
		{ 0x5A3320, { 0x81, 0x3D, 0xB0, 0x7C, 0xBB, 0x00, 0xC8, 0x00, 0x00, 0x00 }, { 0x81, 0x3D, 0xB0, 0x7C, 0xBB, 0x00, 0xFF, 0xFF, 0xFF, 0x7F } },
	});
	// CPlantMgr::_ColEntityCache_Update looks for map models within 340 units
	static GamePatch moreMapModels("ProcObjDrawDist", {
		ReplaceConstant(0x5DC5B3, 0x85F074, searchDistance), ReplaceConstant(0x5DC5C4, 0x85F074, searchDistance),
		ReplaceConstant(0x5DC5D9, 0x85F074, searchDistance), ReplaceConstant(0x5DC5E7, 0x85F074, searchDistance),
		ReplaceConstant(0x5DC569, 0x86BF20, searchDistanceSquared), ReplaceConstant(0x5DC82C, 0x86BF20, searchDistanceSquared),
	});

	static bool installed = false;
	if (IsEnabled() && !installed) {
		if (!AreCalls({ 0x53C5B7, 0x53C159, 0x5DCF87, 0x5DD023, 0x5A3BD1, 0x5A3DCB, 0x40E8FD, 0x40E855, 0x554937, 0x732B92 })) {
			MixSets::lg << "ProcObjDrawDist is ignored, another mod already changes the procedural objects" << "\n";
			MixSets::G_ProcObjDrawDist = -1.0f;
			return;
		}
		installed = true;
		RedirectCall(0x53C5B7, originalExit, RemoveAllObjects);
		RedirectCall(0x53C159, originalUpdate, Update);
		RedirectCall(0x5DCF87, originalProcessEntity, ProcessEntity);
		RedirectCall(0x5DD023, originalProcessEntity, ProcessEntity);
		RedirectCall(0x5A3BD1, originalAddObject, AddObject);
		RedirectCall(0x5A3DCB, originalAddObject, AddObject);
		RedirectCall(0x40E8FD, originalLoadCollision, LoadCollision);
		RedirectCall(0x40E855, originalLoadCollision, LoadCollision); // While a remote-controlled vehicle is used
		RedirectCall(0x554937, originalVisibility, SetupVisibility);
		RedirectCall(0x732B92, originalFade, CalculateFade);
	}
	static bool wasEnabled = false;
	if (IsEnabled()) {
		ReadSurfaces();
		UpdateDistances();
		if (!wasEnabled)
			StartAgain();
	}
	wasEnabled = IsEnabled();
	noMatrixLimit.Set(IsEnabled());
	moreMapModels.Set(IsEnabled());
}
