#include "ProcObjects.h"
#include "MixSets.h"
#include "GamePatch.h"
#include "ProcObjPlacement.h"
#include "RendererHooks.h"
#include "CCamera.h"
#include "CColStore.h"
#include "CGame.h"
#include "CKeyGen.h"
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
#include "Fx_c.h"
#include <game_sa\common.h>
#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
	constexpr float GRASS_DISTANCE = 100.0f;  // Of the original game, for grass and for objects
	constexpr float MAX_GRASS_DISTANCE = 170.0f; // For MaxGrassDist = 150
	constexpr float FADE_DISTANCE = 20.0f;    // Objects are still visible this far behind their draw distance
	constexpr float KEEP_DISTANCE = 10.0f;    // Triangles are removed this much later, so they don't come and go at the border
	constexpr float COL_AREA_MARGIN = 120.0f; // The game has already added this to the areas of the collision files
	constexpr float FULL_DENSITY = 0.5f;      // Up to this part of the draw distance. Behind that there are fewer and fewer objects
	constexpr float VISIBLE_RADII = 200.0f;   // Objects aren't drawn further away than this many times their radius
	constexpr float TOUCH_DISTANCE = 30.0f;   // Trees and cacti can be knocked over at least up to here
	constexpr int MAX_TOUCHABLE = 120;        // The game allows 150, together with the lost parts of vehicles and others
	constexpr float MAX_DENSITY = 4.0f;       // Times the original one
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
		struct Scale {
			float min, max;
			float minZ, maxZ;
		};

		unsigned char surface;
		char pad1[3];
		int model;
		float spacing;
		float inverseSpacingSquared; // Objects per square meter
		float minDistanceSquared;
		float minRotation, maxRotation;
		Scale scale;
		float minOffsetZ, maxOffsetZ;
		bool align;
		char pad2[3];
		float useGrid;
		ProcObjectList objects;
	};
	static_assert(offsetof(ProcSurfaceInfo, minDistanceSquared) == 0x10 && offsetof(ProcSurfaceInfo, align) == 0x34);
	static_assert(offsetof(ProcSurfaceInfo, scale) == 0x1C && offsetof(ProcSurfaceInfo, useGrid) == 0x38);
	static_assert(offsetof(ProcSurfaceInfo, objects) == 0x3C && sizeof(ProcSurfaceInfo) == 0x48);

	// Parts of a collision model, stored in front of its triangles
	struct FaceGroup {
		CVector min, max;
		unsigned short first, last;
	};
	static_assert(sizeof(FaceGroup) == 0x1C);

	const float& maxGrassDist = *reinterpret_cast<const float*>(0x8D132C);
	int& numMatrices = *reinterpret_cast<int*>(0xBB7CB0);
	uint16_t& numTempObjects = *reinterpret_cast<uint16_t*>(0xBB4A70);
	CPool<CPtrNodeSingleLink>*& ptrNodeSinglePool = *reinterpret_cast<CPool<CPtrNodeSingleLink>**>(0xB74484); // Declared in CPools, but missing in its .cpp
	const int& numSurfaceInfos = *reinterpret_cast<const int*>(0xBB7CB4);
	ProcSurfaceInfo* const surfaceInfos = reinterpret_cast<ProcSurfaceInfo*>(0xBB7CB8);
	ProcObjectList& unusedObjects = *reinterpret_cast<ProcObjectList*>(0xBBC8B8);

	CPlantLocTri*& unusedTriangles = *reinterpret_cast<CPlantLocTri**>(0xC03984);
	CPlantLocTri** const usedTriangles = reinterpret_cast<CPlantLocTri**>(0xC03988); // 4 lists, for the kinds of grass
	CPlantColEntEntry*& unusedEntities = *reinterpret_cast<CPlantColEntEntry**>(0xC03998);
	CPlantColEntEntry*& usedEntities = *reinterpret_cast<CPlantColEntEntry**>(0xC0399C);
	constexpr int OBJECTS_ONLY = 3; // Triangles without grass are in the last list

	CMatrixLink* const matrixLists = reinterpret_cast<CMatrixLink*>(0xB74288); // Head and tail of: dynamic, static, free
	CMatrixLink& freeMatricesHead = matrixLists[4];
	CMatrixLink& freeMatricesTail = matrixLists[5];

	// ---- Original functions

	using InitFunction = bool(__thiscall*)(void*);
	using ExitFunction = void(__thiscall*)(void*);
	using UpdateFunction = bool(__cdecl*)(const CVector*);
	using ProcessEntityFunction = bool(__cdecl*)(CPlantColEntEntry*, const CVector*, int);
	using ScatterFunction = int(__thiscall*)(ProcSurfaceInfo*, CPlantLocTri*);
	using AddObjectFunction = ProcObjectItem*(__thiscall*)(ProcSurfaceInfo*, CVector, CVector, int);
	using LoadCollisionFunction = void(__cdecl*)(CVector, int);
	using FadeFunction = int(__cdecl*)(CBaseModelInfo*, CEntity*, float);

	InitFunction originalInit;
	ExitFunction originalExit;
	UpdateFunction originalUpdate;
	ProcessEntityFunction originalProcessEntity;
	ScatterFunction originalScatter = reinterpret_cast<ScatterFunction>(0x5A3850);
	AddObjectFunction originalAddObject = reinterpret_cast<AddObjectFunction>(0x5A32D0);
	LoadCollisionFunction originalLoadCollision;
	FadeFunction originalFade;

	float DistanceSquared(const CVector& a, const CVector& b) {
		const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
		return x * x + y * y + z * z;
	}

	// ---- Settings

	bool IsEnabled() {
		return MixSets::G_ProcObjDrawDist >= 0.0f;
	}

	// The densities and the natural placement also work without the draw distance
	bool IsCustom() {
		return MixSets::G_ProcObjNaturalPlacement || std::ranges::any_of(MixSets::G_ProcObjDensity, [](float density) { return density >= 0.0f; });
	}

	float availableDistance = 1.0f; // Part of the setting, less if there are too many objects
	float drawDistance, nearDistance;
	float objectDistance, grassDistance;
	float searchDistance, searchDistanceSquared; // To the map models with the triangles for the objects
	float zoom; // Of the camera or a sniper rifle, 1 = none

	// The renderer ignores normal models which are further away. 300 units, Project2DFX makes it more
	float RendererDistance() {
		constexpr uintptr_t COMPARE = 0x5545E6; // fcomp dword ptr [...], in CRenderer::SetupEntityVisibility
		return injector::ReadMemory<uint16_t>(COMPARE) == 0x1DD8 ? **reinterpret_cast<const float* const*>(COMPARE + 2) : 300.0f;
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

	// ---- Lines of procobj.dat

	// Closer to the camera than this, the game creates no objects of a line. So with this distance it never does
	constexpr float NEVER = FLT_MAX;

	bool IsHidden(const ProcSurfaceInfo& info) {
		return info.minDistanceSquared == NEVER;
	}

	using Group = ProcObjects::Group;

	// Names of other mods have no group, they stay as they are
	int FindGroup(const ProcSurfaceInfo& info) {
		static const auto groups = [] {
			std::unordered_map<unsigned int, int> groups;
			const auto add = [&](Group group, std::initializer_list<const char*> names) {
				for (const char* name : names)
					groups[CKeyGen::GetUppercaseKey(name)] = group;
			};
			const auto addNumbered = [&](Group group, const char* format, int last) {
				for (int i = 1; i <= last; ++i) {
					char name[32];
					snprintf(name, sizeof(name), format, i);
					groups[CKeyGen::GetUppercaseKey(name)] = group;
				}
			};
			add(Group::GRASS, { "gen_tallgrsnew", "veg_procgrasspatch", "procweegrs", "genVEG_tallgrass" });
			addNumbered(Group::GRASS, "genVEG_tallgrass%02d", 12);
			add(Group::FLOWERS, { "veg_procfpatch", "veg_procfpatch01", "veg_procfpatchwee", "veg_Pflowerswee", "veg_Pflowers2wee" });
			addNumbered(Group::FLOWERS, "veg_Pflowers%02d", 4);
			add(Group::BUSHES, { "genVEG_bushy", "sand_combush1", "sand_combush02", "sand_combush03", "sm_bush_large_1" });
			addNumbered(Group::BUSHES, "genVEG_bush%02d", 19);
			addNumbered(Group::BUSHES, "sand_plant%02d", 5);
			add(Group::CACTI, { "sjmcacti2", "sm_des_pcklypr1", "sand_josh1", "sand_josh2" });
			add(Group::TREES, { "sm_fir_scabg_PO", "Ash_PO", "Cedar1_PO", "Cedar2_PO", "Cedar3_PO", "Elmtreegrn_PO", "Elmtreegrn2_PO", "Locust_PO",
				"Pinebg_PO", "Elmred_PO", "Elmdead_PO", "Hazelweetree_PO", "Elmredsm_PO", "Elmsparsesm_PO", "Elmweesm_PO" });
			addNumbered(Group::TREES, "DEAD_TREE_%d", 20);
			add(Group::ROCKS, { "p_rubble", "p_rubble2", "p_rubble03", "p_rubble04col", "p_rubble04bcol", "p_rubble05col", "p_rubble0bcol",
				"p_rubblebig", "rockbrkq", "sm_scrub_rock3" });
			add(Group::SEA_FLOOR, { "seaweed", "Starfish" });
			addNumbered(Group::SEA_FLOOR, "searock%02d", 6);
			return groups;
		}();
		const CBaseModelInfo* const model = GetModel(info.model);
		const auto found = model ? groups.find(model->m_nKey) : groups.end();
		if (found == groups.end())
			return Group::NO_GROUP;
		const bool isUnderwater = plugin::CallMethodAndReturn<bool, 0x55E710>(0xB79538, int(info.surface));
		return isUnderwater ? Group::SEA_FLOOR : found->second; // There is rubble too
	}

	struct Line {
		int group = Group::NO_GROUP;
		float minDistanceSquared = 0.0f; // Of the game, while the line is hidden
	};
	std::vector<Line> lines; // Like surfaceInfos

	// Also right when its collision file isn't loaded. The game sets this flag at the start, and never clears it
	bool HasCollision(const CBaseModelInfo* model) {
		return model->m_pColModel && model->m_pColModel->m_bHasCollisionVolumes;
	}

	bool IsObstacle(const CBaseModelInfo* model) {
		return HasCollision(model) || model->m_nObjectInfoIndex != -1;
	}

	// The other players would still see it, and crash into it
	bool IsSameForAllPlayers(int index) {
		const CBaseModelInfo* const model = GetModel(surfaceInfos[index].model);
		return MixSets::inSAMP && model && IsObstacle(model);
	}

	// Times the original one
	float GetDensity(int index) {
		const int group = lines[index].group;
		const float density = group == Group::NO_GROUP ? -1.0f : MixSets::G_ProcObjDensity[group];
		return density < 0.0f || IsSameForAllPlayers(index) ? 1.0f : (std::min)(density, MAX_DENSITY);
	}

	// ProcSurfaceInfo_c::Exit doesn't update the counters of the game
	void RemoveObjects(ProcSurfaceInfo& info) {
		for (const ProcObjectItem* item = info.objects.head; item; item = item->next) {
			numTempObjects -= item->object->m_nType == ENTITY_TYPE_OBJECT;
			numMatrices -= item->hasMatrix;
		}
		plugin::CallMethod<0x5A3270>(&info);
	}

	// ---- Natural placement, see ProcObjPlacement.h

	struct GroundOfSurface {
		ProcObjPlacement::Ground ground;
		bool isReady = false;
	};
	GroundOfSurface grounds[256];

	// The placements of the last triangle, the game asks for each line separately
	struct {
		bool isValid = false;
		int surface;
		CVector corners[3];
		std::vector<ProcObjPlacement::Placement> list;
	} placements;

	void ForgetGrounds() {
		for (GroundOfSurface& ground : grounds)
			ground.isReady = false;
		placements.isValid = false;
	}

	// A rigid grid is meant to look like one
	bool IsNatural(int index) {
		return MixSets::G_ProcObjNaturalPlacement && surfaceInfos[index].useGrid == 0.0f && !IsSameForAllPlayers(index);
	}

	float GetHeight(const CColModel* collision) {
		return collision->m_boundBox.m_vecMax.z - collision->m_boundBox.m_vecMin.z;
	}

	// More than half of the rocks on mountains are so deep in the ground that nobody can see them
	bool IsBuried(const ProcSurfaceInfo& info) {
		const CColModel* const collision = GetModel(info.model)->m_pColModel;
		return collision && GetHeight(collision) * (std::max)(info.scale.maxZ, 1.0f) + info.maxOffsetZ < -0.5f;
	}

	// A bit above the ground, as if it was an egg that fills its bounding box. Trees are narrow there, and so are rocks which are almost buried
	float GetRadiusOnGround(const ProcSurfaceInfo& info) {
		const CColModel* const collision = GetModel(info.model)->m_pColModel;
		if (!collision || GetHeight(collision) <= 0.0f)
			return 0.0f;
		const CBoundingBox& box = collision->m_boundBox;
		const float radius = (box.m_vecMax.x - box.m_vecMin.x + box.m_vecMax.y - box.m_vecMin.y) * 0.25f;
		const float height = (0.5f - (info.minOffsetZ + info.maxOffsetZ) * 0.5f) / (GetHeight(collision) * 0.5f) - 1.0f; // -1 = bottom, 1 = top
		return radius * std::sqrt((std::max)(1.0f - height * height, 0.0f));
	}

	const ProcObjPlacement::Ground& GetGround(int surface) {
		GroundOfSurface& result = grounds[surface];
		if (result.isReady)
			return result.ground;

		std::vector<ProcObjPlacement::Kind> kinds;
		for (int i = 0; i < int(lines.size()); ++i) {
			const ProcSurfaceInfo& info = surfaceInfos[i];
			if (info.surface != surface || IsHidden(info) || !IsNatural(i) || IsBuried(info))
				continue;

			const CBaseModelInfo* const model = GetModel(info.model);
			ProcObjPlacement::Kind kind = { i, model->m_nKey, info.inverseSpacingSquared * GetDensity(i) };
			switch (lines[i].group) {
			case Group::TREES:
			case Group::CACTI:
				kind.steepest = 0.5f, kind.flattest = 0.75f; // 60 and 41 degrees
				break;
			case Group::GRASS:
			case Group::FLOWERS:
			case Group::BUSHES:
				kind.steepest = 0.3f, kind.flattest = 0.55f; // 73 and 57 degrees
				break;
			}
			kind.isObstacle = IsObstacle(model);
			kind.radius = kind.isObstacle ? GetRadiusOnGround(info) : 0.0f;
			kinds.push_back(kind);
		}
		result.ground.Set(std::move(kinds), surface);
		result.isReady = true;
		return result.ground;
	}

	std::vector<CVector>* recordedPositions = nullptr; // AddObject only writes them down while this is set
	bool isAddObjectHooked = false;

	// Rocks and trees which are at their original places, in SA-MP
	const std::vector<ProcObjPlacement::Obstacle>& GetOriginalObstacles(CPlantLocTri* triangle) {
		static std::vector<ProcObjPlacement::Obstacle> obstacles;
		static std::vector<CVector> positions;
		obstacles.clear();
		if (!isAddObjectHooked)
			return obstacles;
		for (int i = 0; i < int(lines.size()); ++i) {
			ProcSurfaceInfo& info = surfaceInfos[i];
			if (info.surface != triangle->m_nSurfaceType || !IsSameForAllPlayers(i))
				continue;
			const float radius = GetRadiusOnGround(info);
			if (radius <= 0.0f)
				continue;
			positions.clear();
			recordedPositions = &positions;
			const float minDistanceSquared = std::exchange(info.minDistanceSquared, 0.0f);
			originalScatter(&info, triangle);
			info.minDistanceSquared = minDistanceSquared;
			recordedPositions = nullptr;
			for (const CVector& position : positions)
				obstacles.push_back({ { position.x, position.y, position.z }, radius });
		}
		return obstacles;
	}

	const std::vector<ProcObjPlacement::Placement>& GetPlacements(CPlantLocTri* triangle) {
		const CVector corners[3] = { triangle->m_V1, triangle->m_V2, triangle->m_V3 };
		const int surface = triangle->m_nSurfaceType;
		const ProcObjPlacement::Ground& ground = GetGround(surface);
		if (placements.isValid && placements.surface == surface && memcmp(placements.corners, corners, sizeof(corners)) == 0)
			return placements.list;

		const auto toPoint = [](const CVector& v) { return ProcObjPlacement::Point{ v.x, v.y, v.z }; };
		ground.Place(toPoint(corners[0]), toPoint(corners[1]), toPoint(corners[2]),
			[&]() -> const auto& { return GetOriginalObstacles(triangle); }, placements.list);
		placements.isValid = true;
		placements.surface = surface;
		std::copy(std::begin(corners), std::end(corners), placements.corners);
		return placements.list;
	}

	// Hides the lines without objects. Returns true if the settings are different than before
	bool UpdateLines() {
		if (int(lines.size()) != numSurfaceInfos)
			lines.assign(numSurfaceInfos, Line());
		ForgetGrounds();

		for (int i = 0; i < numSurfaceInfos; ++i) {
			ProcSurfaceInfo& info = surfaceInfos[i];
			lines[i].group = FindGroup(info);
			const bool hide = GetDensity(i) <= 0.0f || info.spacing <= 0.0f; // The game also keeps lines with a model that doesn't exist
			if (hide == IsHidden(info))
				continue;
			if (hide) {
				lines[i].minDistanceSquared = std::exchange(info.minDistanceSquared, NEVER);
				RemoveObjects(info);
			}
			else
				info.minDistanceSquared = lines[i].minDistanceSquared;
		}

		static std::vector<float> lastSettings(std::size(MixSets::G_ProcObjDensity) + 1, -1.0f);
		std::vector<float> settings(std::begin(MixSets::G_ProcObjDensity), std::end(MixSets::G_ProcObjDensity));
		settings.push_back(MixSets::G_ProcObjNaturalPlacement ? 1.0f : -1.0f);
		return std::exchange(lastSettings, settings) != settings;
	}

	// ProcObjectMan_c::Init, when a savegame is loaded or a new game starts. It reads procobj.dat again
	bool __fastcall InitObjects(void* manager) {
		const bool result = originalInit(manager);
		lines.clear();
		UpdateLines();
		return result;
	}

	void UpdateSurfaces() {
		for (Surface& surface : surfaces) {
			surface.touchable = false;
			surface.modelsLoaded = true;
			surface.objectDistance = 0.0f;
		}
		for (int i = 0; i < numSurfaceInfos; ++i) {
			if (IsHidden(surfaceInfos[i]))
				continue;
			Surface& surface = surfaces[surfaceInfos[i].surface];
			const CBaseModelInfo* const model = GetModel(surfaceInfos[i].model);
			// From above the water, objects on the sea floor can't be seen far away
			const bool isHidden = surface.underwater && CWeather::UnderWaterness <= 0.0f;
			surface.touchable = surface.touchable || model->m_nObjectInfoIndex != -1;
			surface.modelsLoaded = surface.modelsLoaded && model->m_pRwObject;
			surface.objectDistance = (std::max)(surface.objectDistance, isHidden ? GRASS_DISTANCE : CreationDistance(DrawDistance(model)));
		}
	}

	// As far as it is drawn, see CPlantMgr::Render and CGrassRenderer::DrawTriPlants
	float GrassDistance() {
		const int quality = g_fx.GetFxQuality();
		if (quality == FXQUALITY_LOW || injector::ReadMemory<uint8_t>(0x5DBAE0) == 0xC3) // NoGrass
			return GRASS_DISTANCE;
		const float share = quality == FXQUALITY_MEDIUM ? **reinterpret_cast<const float* const*>(0x5DAD88 + 2) : 1.0f;
		return std::clamp(maxGrassDist * share + 20.0f, GRASS_DISTANCE, MAX_GRASS_DISTANCE); // It fades out over 20 units
	}

	void UpdateDistances() {
		drawDistance = (std::min)(MixSets::G_ProcObjDrawDist, RendererDistance() - FADE_DISTANCE);
		nearDistance = (std::min)(drawDistance, GRASS_DISTANCE);
		drawDistance = (std::max)(drawDistance * availableDistance, nearDistance);
		objectDistance = CreationDistance(drawDistance);
		grassDistance = GrassDistance();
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
		return HasCollision(GetModel(info.model));
	}

	// Nobody should get stuck in an object which appears close to the camera
	bool IsOccupied(const CVector& position, float radius) {
		return DistanceSquared(position, TheCamera.GetPosition()) < GRASS_DISTANCE * GRASS_DISTANCE
			&& CWorld::TestSphereAgainstWorld(position, radius + 2.0f, nullptr, false, true, true, false, false, false);
	}

	bool isTouchable = false;   // What is created now can be knocked over
	bool isReplacement = false; // The same objects have been there before
	bool checksPlace = true;
	bool isStartingAgain = false; // The settings have changed, without the draw distance

	// What happened to the objects of this triangle
	bool wasOccupied = false; // Somebody was in the way
	bool wasLimited = false;  // There were too many which can be knocked over
	bool wasFull = false;

	ProcObjectItem* CreateObject(ProcSurfaceInfo* info, const CVector& position, const CVector& normal, int lighting) {
		CBaseModelInfo* const model = GetModel(info->model);
		const bool isLimited = numTempObjects >= MAX_TOUCHABLE;
		if (model->m_nObjectInfoIndex == -1 || (isTouchable && !isLimited))
			return originalAddObject(info, position, normal, lighting);

		// Then the game creates a building. Only these get a random size, it would change when somebody comes closer
		wasLimited = wasLimited || isTouchable;
		const short objectInfo = std::exchange(model->m_nObjectInfoIndex, short(-1));
		const auto scale = std::exchange(info->scale, { 1.0f, 1.0f, 1.0f, 1.0f });
		ProcObjectItem* const added = originalAddObject(info, position, normal, lighting);
		info->scale = scale;
		model->m_nObjectInfoIndex = objectInfo;
		return added;
	}

	template<class Function>
	Function GetCalled(uintptr_t address) {
		return reinterpret_cast<Function>(injector::GetBranchDestination(address, false).as_int()); // No VirtualProtect, it took 1% of the time while flying
	}

	// If it gets a new RenderWare object later, that isn't scaled anymore
	void KeepSize(ProcObjectItem* item) {
		if (item->object->m_nType == ENTITY_TYPE_BUILDING)
			item->object->bStreamingDontDelete = true;
	}

	// The places of the next objects depend on how many random numbers this one uses
	ProcObjectItem* SkipObject() {
		const auto random = GetCalled<int(__cdecl*)()>(0x5A3476); // SkyGfx has its own
		for (int i = 0; random && i < 4; ++i)
			random();
		return nullptr;
	}

	ProcObjectItem* __fastcall AddObject(ProcSurfaceInfo* info, void*, CVector position, CVector normal, int lighting) {
		if (recordedPositions) {
			recordedPositions->push_back(position);
			return SkipObject();
		}
		if (!IsEnabled()) {
			if (isStartingAgain && IsSolid(*info) && IsOccupied(position, GetModel(info->model)->m_pColModel->m_boundSphere.m_fRadius))
				return SkipObject();
			ProcObjectItem* const item = unusedObjects.head;
			ProcObjectItem* const added = originalAddObject(info, position, normal, lighting);
			if (!added && item && unusedObjects.head != item)
				AddUnusedObject(item);
			if (added && IsCustom())
				KeepSize(added);
			return added;
		}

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
		KeepSize(added);
		return added;
	}

	// Without its model an object is created too, but it never gets its random size. Returns true if all of them are there
	bool RequestModels(int surface) {
		bool areLoaded = true;
		for (int i = 0; i < numSurfaceInfos; ++i) {
			if (surfaceInfos[i].surface == surface && !IsHidden(surfaceInfos[i]) && !GetModel(surfaceInfos[i].model)->m_pRwObject) {
				CStreaming::RequestModel(surfaceInfos[i].model, 0);
				areLoaded = false;
			}
		}
		return areLoaded;
	}

	// ProcSurfaceInfo_c::AddObjects, for a triangle and a line of procobj.dat with the same surface
	int __fastcall Scatter(ProcSurfaceInfo* info, void*, CPlantLocTri* triangle) {
		const int index = int(info - surfaceInfos);
		if (index >= int(lines.size()) || (!IsCustom() && !IsEnabled()))
			return originalScatter(info, triangle);
		const float density = GetDensity(index);
		const CVector center = (triangle->m_V1 + triangle->m_V2 + triangle->m_V3) * (1.0f / 3.0f);
		if (density <= 0.0f || DistanceSquared(center, TheCamera.GetPosition()) < info->minDistanceSquared)
			return 0;
		// None of them, the game tries it again until at least one is added
		if (!IsEnabled() && !RequestModels(triangle->m_nSurfaceType))
			return 0;
		if (!IsNatural(index)) {
			const float spacing = std::exchange(info->spacing, info->spacing / std::sqrt(density));
			const float inverseSpacingSquared = std::exchange(info->inverseSpacingSquared, info->inverseSpacingSquared * density);
			const int numAdded = originalScatter(info, triangle);
			info->spacing = spacing;
			info->inverseSpacingSquared = inverseSpacingSquared;
			return numAdded;
		}

		const auto& list = GetPlacements(triangle);
		if (std::ranges::none_of(list, [&](const auto& placement) { return placement.id == index; }))
			return 0;

		CVector normal = CVector::Cross(triangle->m_V3 - triangle->m_V1, triangle->m_V2 - triangle->m_V1);
		normal *= 1.0f / normal.Magnitude(); // Triangles without a surface have no placements

		// AddObject gets the size and rotation from them
		const auto random = GetCalled<int(__cdecl*)()>(0x5A3C75);
		const auto setSeed = GetCalled<void(__cdecl*)(unsigned int)>(0x5A3C7D);
		const int oldSeed = random();
		int numAdded = 0;
		for (const auto& placement : list) {
			if (placement.id != index)
				continue;
			setSeed(placement.seed);
			const CVector position(placement.position.x, placement.position.y, placement.position.z);
			if (ProcObjectItem* const added = AddObject(info, nullptr, position, normal, triangle->m_nLighting)) {
				added->triangle = triangle;
				++numAdded;
			}
		}
		setSeed(oldSeed);
		return numAdded;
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
			return info.surface != triangle->m_nSurfaceType || distance >= info.minDistanceSquared || !IsSolid(info) || IsHidden(info);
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

	// All lines of procobj.dat for this ground, however close the camera is
	template<class Filter>
	void AddLines(CPlantLocTri* triangle, Filter filter) {
		for (int i = 0; i < numSurfaceInfos; ++i) {
			ProcSurfaceInfo& info = surfaceInfos[i];
			if (info.surface != triangle->m_nSurfaceType || IsHidden(info) || !filter(info))
				continue;
			const float minDistanceSquared = std::exchange(info.minDistanceSquared, 0.0f);
			if (Scatter(&info, nullptr, triangle) > 0)
				triangle->m_createdObjects = true;
			info.minDistanceSquared = minDistanceSquared;
		}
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
		if (!surfaces[triangle->m_nSurfaceType].modelsLoaded) {
			RequestModels(triangle->m_nSurfaceType);
			return;
		}

		isTouchable = IsInTouch(triangle, camera, TOUCH_DISTANCE);
		checksPlace = !isReplacement || triangle->m_pad & OCCUPIED;
		wasOccupied = wasLimited = wasFull = false;
		AddLines(triangle, [&](const ProcSurfaceInfo& info) { return IsSolid(info) ? addSolid : addPlain; });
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
		const float keepPlants = grassDistance + KEEP_DISTANCE;

		for (int i = turn == ALL_TRIANGLES ? 0 : turn; i < entry->m_nNumTris; i += turn == ALL_TRIANGLES ? 1 : 8) {
			CPlantLocTri*& triangle = entry->m_LocTriArray[i];
			if (!triangle)
				continue;

			const float distance = TriangleDistanceSquared(triangle->m_V1, triangle->m_V2, triangle->m_V3, camera);
			const Surface& surface = surfaces[triangle->m_nSurfaceType];
			if (surface.objects && surface.objectDistance > 0.0f)
				triangle->m_createsObjects = true; // It can be from a time when all objects of this ground were turned off
			bool keep;
			if (triangle->m_createsObjects) {
				if (triangle->m_createsPlants) {
					if (distance >= keepPlants * keepPlants)
						RemovePlants(triangle);
				}
				else if (distance < grassDistance * grassDistance && surface.plants)
					AddPlants(triangle);

				// Where the grass is further away than the objects, they still come and go at their own distance
				const bool isNew = grassDistance > GRASS_DISTANCE && triangle->m_createsPlants && !triangle->m_createdObjects;
				const float keepObjects = surface.objectDistance + (isNew ? 0.0f : KEEP_DISTANCE);
				keep = distance < keepObjects * keepObjects;
				if (!keep && triangle->m_createsPlants) {
					if (triangle->m_createdObjects)
						RemoveObjects(triangle);
					continue;
				}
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
			plants = plants && distance < grassDistance * grassDistance;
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
			if (IsInReach(group, transform, *camera, (std::max)(objectDistance, grassDistance)))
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

	// Replaces everything that was created with the old settings
	void StartAgain() {
		const CVector camera = TheCamera.GetPosition();
		std::vector<std::pair<float, CPlantLocTri*>> triangles;
		for (CPlantColEntEntry* entry = usedEntities; entry; entry = entry->m_pNextEntry) {
			for (int i = 0; entry->m_LocTriArray && i < entry->m_nNumTris; ++i) {
				CPlantLocTri*& triangle = entry->m_LocTriArray[i];
				if (!triangle)
					continue;
				if (triangle->m_createdObjects)
					RemoveObjects(triangle);
				triangle->m_pad = 0; // The game doesn't know our bits, they can be from anything
				if (IsEnabled())
					continue; // ProcessEntity adds the new ones

				// The game only removes them while the collision of the map model is loaded, and that isn't needed so far away anymore
				const float distance = TriangleDistanceSquared(triangle->m_V1, triangle->m_V2, triangle->m_V3, camera);
				if (distance >= GRASS_DISTANCE * GRASS_DISTANCE) {
					ReleaseTriangle(triangle);
					triangle = nullptr;
				}
				else if (triangle->m_createsObjects)
					triangles.push_back({ distance, triangle });
			}
		}
		if (triangles.empty())
			return;

		// The game would only add them further away from the camera, and it stayed bare here
		for (const auto& [distance, triangle] : triangles)
			RequestModels(triangle->m_nSurfaceType);
		CStreaming::LoadAllRequestedModels(false);

		std::ranges::sort(triangles); // Only 150 of the trees and cacti can exist, so the closest ones first
		isStartingAgain = true;
		for (const auto& [distance, triangle] : triangles)
			AddLines(triangle, [](const ProcSurfaceInfo&) { return true; });
		isStartingAgain = false;
	}

	// ProcObjectMan_c::Exit, before a savegame is loaded or a new game starts. It deletes the objects, but the triangles and the
	// counter of the game don't know that: nothing would grow there until the player has been far away
	void __fastcall RemoveAllObjects(void* manager) {
		if (!IsEnabled() && !IsCustom()) {
			originalExit(manager);
			return;
		}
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
		const float reach = IsEnabled() ? (std::max)(objectDistance, grassDistance) - COL_AREA_MARGIN : 0.0f;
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

	float GetDrawDistance(const CEntity* entity) {
		return DrawDistance(GetModel(entity->m_nModelIndex), entity);
	}

	int SetupVisibility(CEntity* entity, float* distance) {
		if (!HasRoomForMore())
			return RendererHooks::SetupEntityVisibility(entity, distance);
		CBaseModelInfo* const model = GetModel(entity->m_nModelIndex);
		const float ownDistance = DrawDistance(model, entity), end = ownDistance + FADE_DISTANCE;
		if (DistanceSquared(entity->GetPosition(), CRenderer::ms_vecCameraPosition) >= end * end)
			return 0; // Invisible. The game finds that out too, but not as fast
		const DrawDistanceOverride override(model, ownDistance);
		return RendererHooks::SetupEntityVisibility(entity, distance);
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

	// For ProcObjDrawDist and for the natural placement
	bool HookAddObject() {
		if (!isAddObjectHooked && AreCalls({ 0x5A3BD1, 0x5A3DCB })) {
			RedirectCall(0x5A3BD1, originalAddObject, AddObject);
			RedirectCall(0x5A3DCB, originalAddObject, AddObject);
			isAddObjectHooked = true;
		}
		return isAddObjectHooked;
	}

	// Savegames and new games
	bool HookRestart() {
		static bool isHooked = false;
		if (!isHooked && AreCalls({ 0x53C5B7, 0x53BE53 })) {
			RedirectCall(0x53C5B7, originalExit, RemoveAllObjects);
			RedirectCall(0x53BE53, originalInit, InitObjects);
			isHooked = true;
		}
		return isHooked;
	}

	constexpr uintptr_t SCATTER = 0x5A3850;
	constexpr uint8_t SCATTER_BEGINNING[] = { 0x83, 0xEC, 0x7C, 0x53, 0x55, 0x56 };

	// The same instructions, then the rest of the function
	__declspec(naked) void ScatterWithoutHook() {
		__asm {
			sub esp, 7Ch
			push ebx
			push ebp
			push esi
			mov eax, 5A3856h
			jmp eax
		}
	}

	// For the densities and the natural placement. With ProcObjDrawDist the game doesn't get there. The function itself jumps to ours
	// and not the call at 0x5A3F4A, because III.VC.SA.LimitAdjuster has its own loop with another call
	bool HookScatter() {
		static bool isHooked = false;
		if (!isHooked && memcmp(reinterpret_cast<const void*>(SCATTER), SCATTER_BEGINNING, sizeof(SCATTER_BEGINNING)) == 0) {
			injector::MakeJMP(SCATTER, Scatter, true);
			originalScatter = reinterpret_cast<ScatterFunction>(ScatterWithoutHook);
			isHooked = true;
		}
		return isHooked || IsEnabled();
	}
}

void ProcObjects::Setup() {
	static bool wasUsed = false;
	wasUsed = wasUsed || IsEnabled() || IsCustom();
	if (!wasUsed)
		return; // Exactly like the original game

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
		if (!AreCalls({ 0x53C159, 0x5DCF87, 0x5DD023, 0x40E8FD, 0x40E855, 0x732B92 }) || !RendererHooks::HookVisibility() || !HookRestart() || !HookAddObject()) {
			MixSets::lg << "ProcObjDrawDist is ignored, another mod already changes the procedural objects" << "\n";
			MixSets::G_ProcObjDrawDist = -1.0f;
		}
		else {
			installed = true;
			RedirectCall(0x53C159, originalUpdate, Update);
			RedirectCall(0x5DCF87, originalProcessEntity, ProcessEntity);
			RedirectCall(0x5DD023, originalProcessEntity, ProcessEntity);
			RedirectCall(0x40E8FD, originalLoadCollision, LoadCollision);
			RedirectCall(0x40E855, originalLoadCollision, LoadCollision); // While a remote-controlled vehicle is used
			RedirectCall(0x732B92, originalFade, CalculateFade);
		}
	}

	if (IsCustom() && !(HookRestart() & HookScatter() & HookAddObject()))
		MixSets::lg << "The densities and placement of the procedural objects are incomplete, another mod changed the same code" << "\n";

	const bool hasChanged = UpdateLines();
	if (IsEnabled()) {
		ReadSurfaces();
		UpdateDistances();
	}
	RendererHooks::setupVisibility = IsEnabled() ? SetupVisibility : nullptr;
	RendererHooks::drawDistance = IsEnabled() ? GetDrawDistance : nullptr;
	noMatrixLimit.Set(IsEnabled());
	moreMapModels.Set(IsEnabled());

	static bool wasEnabled = false;
	if (std::exchange(wasEnabled, IsEnabled()) != IsEnabled() || hasChanged)
		StartAgain();
}
