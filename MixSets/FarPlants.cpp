#include "FarPlants.h"
#include "MixSets.h"
#include "PlantMesh.h"
#include "RendererHooks.h"
#include "CBuilding.h"
#include "CCamera.h"
#include "CGame.h"
#include "CModelInfo.h"
#include "CPools.h"
#include "CRenderer.h"
#include "CTimer.h"
#include "CWorld.h"
#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <deque>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
	constexpr float CELL_SIZE = 50.0f;
	constexpr float MIN_SWITCH_DISTANCE = 50.0f; // Closer than 40 units, trees and cacti are other objects which can be knocked over
	constexpr float KEEP_DISTANCE = 5.0f;        // A patch stays merged until it is this much closer, so it doesn't change all the time
	constexpr float REACH = 60.0f;               // Meshes are made this much before they can be seen
	constexpr float MAX_SWAY = 2.0f;             // In the wind
	constexpr int CALM_FRAMES = 30;              // Without changes of a patch. The objects of a triangle are checked every 8 frames
	constexpr int PATIENCE = 600;                // Frames until a patch gets a new mesh because of a few new plants
	constexpr double BUILD_TIME = 0.2;           // Milliseconds per frame
	constexpr int MAX_VERTICES = 8192;           // Of a mesh. Fewer if this PC needs too long for that, see GetMeshTime
	constexpr int MAX_MODEL_VERTICES = 2048;     // Of a plant. Larger models take long to read, and with so few in a mesh it doesn't help
	constexpr int MAX_BYTES = 32 << 20;          // About, of all meshes. Direct3D keeps them in memory and on the graphics card
	constexpr float NEVER = FLT_MAX;

	double Milliseconds() {
		static const double frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return double(f.QuadPart); }();
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return double(now.QuadPart) * 1000.0 / frequency;
	}

	// ---- Structures of the game which aren't in the SDK

	struct ProcObjectItem {
		ProcObjectItem* prev;
		ProcObjectItem* next;
		CEntity* object;
	};

	const int& numSurfaceInfos = *reinterpret_cast<const int*>(0xBB7CB4); // Lines of procobj.dat

	ProcObjectItem* FirstObject(int line) {
		return *reinterpret_cast<ProcObjectItem* const*>(0xBB7CB8 + line * 0x48 + 0x3C);
	}

	// Of CCustomBuildingDNPipeline, for each geometry with colors for the night
	struct ExtraColors {
		RwRGBA* night;
		RwRGBA* day;
		float balance;
	};

	ExtraColors& GetExtraColors(const RpGeometry* geometry) {
		return *reinterpret_cast<ExtraColors*>(uintptr_t(geometry) + *reinterpret_cast<const int*>(0x8D12BC));
	}

	static_assert(sizeof(RwResEntry) == 0x18 && sizeof(RxD3D9ResEntryHeader) == 0x40 && sizeof(RxD3D9InstanceData) == 0x24);
	RxD3D9ResEntryHeader* GetInstance(const RpAtomic* atomic) {
		return reinterpret_cast<RxD3D9ResEntryHeader*>(atomic->geometry->repEntry + 1);
	}

	CBaseModelInfo* GetModelInfo(const CEntity* object) {
		return CModelInfo::ms_modelInfoPtrs[object->m_nModelIndex];
	}

	// ---- Models

	// What changes how the game draws a model, apart from its materials. All plants of a mesh are of the same kind
	struct Kind {
		RxPipeline* pipeline;
		int pipelineId;
		int geometryFlags;
		bool hasWind;     // They sway in the shader of SkyGfx
		bool isDrawnLast; // Cacti aren't, they are never transparent
		bool isBackfaceCulled;
		auto operator<=>(const Kind&) const = default;
	};

	struct Model {
		const RpGeometry* geometry = nullptr; // It was read from these
		const RpMeshHeader* meshHeader = nullptr;
		int serialNumber = 0;
		Kind kind = {};
		std::vector<RpMaterial*> materials; // Of its parts
		PlantMesh::Model mesh;
		int numBytes = 0;
		unsigned usedIn = 0; // The mesh for which its parts have the right materials
	};
	std::unordered_map<int, Model> models;

	bool HasWind(const RpAtomic* atomic) {
		const int offset = RpAtomicGetPluginOffset(0xEDED);
		return offset >= 0 && *reinterpret_cast<const uint8_t*>(uintptr_t(atomic) + offset) == 1;
	}

	bool IsBlack(const RwRGBA* colors, int count) {
		return std::all_of(colors, colors + count, [](const RwRGBA& color) { return std::bit_cast<PlantMesh::Color>(color) == 0; });
	}

	bool IsPossible(const RpGeometry* geometry) {
		return geometry->mesh && geometry->numMorphTargets == 1 && geometry->numVertices > 0 && geometry->numVertices <= MAX_MODEL_VERTICES
			&& geometry->numTexCoordSets == 1 && geometry->preLitLum && geometry->morphTarget->verts && !(geometry->flags & rpGEOMETRYNATIVE);
	}

	PlantMesh::Point ToPoint(const RwV3d& v) { return { v.x, v.y, v.z }; }

	void ReadModel(Model& model, const CEntity* plant) {
		const RpAtomic* const atomic = plant->m_pRwAtomic;
		const RpGeometry* const geometry = atomic->geometry;
		const ExtraColors& extra = GetExtraColors(geometry);
		const RwRGBA* const day = extra.day ? extra.day : geometry->preLitLum;
		const RwRGBA* const night = extra.night ? extra.night : day;
		if (IsBlack(night, geometry->numVertices))
			return; // Then SkyGfx always uses the other ones

		model.kind = { atomic->pipeline, plugin::CallAndReturn<int, 0x72FC40>(atomic), int(geometry->flags & (rpGEOMETRYLIGHT | rpGEOMETRYMODULATEMATERIALCOLOR)),
			HasWind(atomic), plant->bDrawLast != 0, plant->bBackfaceCulled != 0 };
		for (int i = 0; i < geometry->numVertices; ++i) {
			const RwTexCoords& texCoord = geometry->texCoords[0][i];
			model.mesh.vertices.push_back({ ToPoint(geometry->morphTarget->verts[i]), { texCoord.u, texCoord.v },
				std::bit_cast<PlantMesh::Color>(day[i]), std::bit_cast<PlantMesh::Color>(night[i]) });
		}
		const auto* const meshes = reinterpret_cast<const RpMesh*>(uintptr_t(geometry->mesh + 1) + geometry->mesh->firstMeshOffset);
		for (int i = 0; i < geometry->mesh->numMeshes; ++i) {
			std::vector<uint16_t> corners = PlantMesh::GetTriangles(meshes[i].indices, meshes[i].numIndices, geometry->mesh->flags & rpMESHHEADERTRISTRIP);
			if (corners.empty())
				continue;
			model.numBytes += int(corners.size() * sizeof(uint16_t));
			model.mesh.parts.push_back({ 0, std::move(corners) });
			model.materials.push_back(meshes[i].material);
		}
		model.mesh.JoinVertices();
		model.numBytes += int(model.mesh.vertices.size() * sizeof(PlantMesh::Vertex));
	}

	int GetSerialNumber(const RpGeometry* geometry) { return geometry->mesh ? geometry->mesh->serialNum : 0; }

	// False if the game has removed the model of the plant, or loaded it again
	bool IsFrom(const Model& model, const CEntity* plant) {
		const RpGeometry* const geometry = plant->m_pRwObject ? plant->m_pRwAtomic->geometry : nullptr;
		return geometry && model.geometry == geometry && model.meshHeader == geometry->mesh && model.serialNumber == GetSerialNumber(geometry);
	}

	// Null if it can't be merged
	Model* GetModel(const CEntity* plant) {
		CBaseModelInfo* const info = GetModelInfo(plant);
		if (!plant->m_pRwObject || plant->m_pRwObject->type != rpATOMIC || info->bAdditiveRender || info->bDontWriteZBuffer || info->m_nNum2dEffects > 0
			|| info->GetTimeInfo()  // Only there at some hours of the day
			|| plant->bLightObject) // It has no colors for the night, the game uses its lights
			return nullptr;
		const RpGeometry* const geometry = plant->m_pRwAtomic->geometry;
		Model& model = models[plant->m_nModelIndex];
		if (!IsFrom(model, plant)) {
			model = {};
			model.geometry = geometry;
			model.meshHeader = geometry->mesh;
			model.serialNumber = GetSerialNumber(geometry);
			if (IsPossible(geometry))
				ReadModel(model, plant);
		}
		return model.mesh.parts.empty() ? nullptr : &model;
	}

	// Without the number of its users
	bool IsSameMaterial(const RpMaterial* a, const RpMaterial* b) {
		const int size = *reinterpret_cast<const int*>(0x8D62A4); // With plugins
		return a == b || (memcmp(a, b, offsetof(RpMaterial, refCount)) == 0 && memcmp(a + 1, b + 1, size - sizeof(RpMaterial)) == 0);
	}

	// ---- Patches

	struct Mesh {
		uint8_t entity[0x38] = {}; // For the list of transparent objects. SkyGfx only draws those in its reflections which are buildings
		RpAtomic* atomic = nullptr; // It only has a frame while it is drawn
		Kind kind = {};
		CVector center;          // Of the patch
		float radius = 0.0f;
		int numParts = 0, numVertices = 0, numTriangles = 0;
		int numDrawn = 0;        // Plants, in the current scan
		std::vector<float> keys; // Of its plants, from high to low
		std::vector<int> ends;   // See PlantMesh::Mesh::CountTriangles

		int NumBytes() const { return numVertices * int(sizeof(PlantMesh::Vertex)) + numTriangles * 6; }

		Mesh() { entity[0x36] = ENTITY_TYPE_BUILDING; }

		~Mesh() {
			if (atomic)
				RpAtomicDestroy(atomic);
		}
	};

	// The plants of one cell of the map
	struct Patch {
		std::vector<const CEntity*> plants;
		std::vector<std::unique_ptr<Mesh>> meshes;
		CVector min, max;         // Positions of the plants
		float maxDistance = 0.0f; // Nothing of it can be seen from further away
		unsigned changed = 0;     // Frame
		int numMissing = 0;       // Plants which are new since the meshes were made
	};

	// What every scan has to know about a patch
	struct Range {
		CVector center;
		float radius = 0.0f; // To the plant which is the furthest away from the center
		float maxKey = -NEVER;
		bool isMerged = false;
	};

	struct Slot {
		float key = -NEVER; // It isn't in a mesh
		unsigned short patch = 0;
		bool hadModel = true; // When its patch was read, see IsJobPossible
	};

	constexpr int NO_PATCH = 0;
	float switchDistance = 0.0f;
	unsigned frame = 0;        // The game starts again with its own number when it loads a savegame
	// When the game exits, RenderWare is gone before this plugin. So everything that owns meshes is never destroyed
	std::deque<Patch>& patches = *new std::deque<Patch>;
	std::vector<std::unique_ptr<Mesh>>& graveyard = *new std::vector<std::unique_ptr<Mesh>>; // They can still be in the list of transparent objects
	std::vector<Range> ranges; // Of each patch
	std::vector<float> cuts;   // Of each patch: plants with at least this key are merged at the moment
	std::vector<int> unusedPatches;
	std::unordered_map<int, int> patchAt;
	std::vector<Slot> slots;   // For each building of the pool
	int usedBytes = 0;
	bool hasNightShader = false; // Of SkyGfx. Without it, a mesh has the colors of day or of night
	float balance = 0.0f;        // Of these meshes. 0 = day, 1 = night

	unsigned GetIndex(const CEntity* building) {
		return unsigned(static_cast<const CBuilding*>(building) - CPools::ms_pBuildingPool->m_pObjects);
	}

	int GetPlace(const CVector& position) {
		return int(std::floor(position.x / CELL_SIZE)) * 0x10000 + int(std::floor(position.y / CELL_SIZE));
	}

	float GetDrawDistance(const CEntity* plant) {
		// There is none while the ini is reloaded and ProcObjDrawDist was turned off
		return RendererHooks::drawDistance ? RendererHooks::drawDistance(plant) : 0.0f;
	}

	// From now on the game draws its plants
	void RemoveMeshes(int id) {
		Patch& patch = patches[id];
		if (patch.meshes.empty())
			return;
		for (const CEntity* plant : patch.plants)
			slots[GetIndex(plant)].key = -NEVER;
		for (auto& mesh : patch.meshes) {
			usedBytes -= mesh->NumBytes();
			graveyard.push_back(std::move(mesh));
		}
		patch.meshes.clear();
		patch.numMissing = int(patch.plants.size());
		ranges[id] = {};
		cuts[id] = NEVER;
	}

	int AddPatch(int place) {
		if (unusedPatches.empty()) {
			unusedPatches.push_back(int(patches.size()));
			patches.emplace_back();
			ranges.emplace_back();
			cuts.push_back(NEVER);
		}
		const int id = unusedPatches.back();
		unusedPatches.pop_back();
		patches[id].min = { NEVER, NEVER, NEVER };
		patches[id].max = { -NEVER, -NEVER, -NEVER };
		patches[id].maxDistance = 0.0f;
		patches[id].numMissing = 0;
		return patchAt[place] = id;
	}

	// ---- Building the meshes, step by step

	struct Plant {
		const CEntity* object;
		Model* model;
		CVector position;
		float distance; // Draw distance
		float key;
	};

	struct Job {
		int patch = NO_PATCH;
		size_t numRead = 0;         // Plants of the patch
		bool isSorted = false;      // After all of them were read
		std::vector<Plant> plants;  // Those which can be merged
		size_t first = 0, next = 0; // Of the current mesh, and behind it
		CVector center;
		float radius = 0.0f;
		std::vector<std::unique_ptr<Mesh>> meshes;
	};
	Job& job = *new Job; // Also never destroyed

	bool AreColorsReady() {
		return hasNightShader || balance == 0.0f || balance == 1.0f;
	}

	bool HasNightColors() {
		return !hasNightShader && balance == 1.0f;
	}

	PlantMesh::Mesh joined; // The current mesh
	std::vector<RpMaterial*> materials;
	unsigned meshNumber = 1;
	unsigned nextSearch = 0; // Frame

	// Only the buffers of a mesh take long, and they can't be made in several steps. How long depends on the PC, so it is
	// measured. A part of that is always the same, as if each mesh had this many more vertices
	constexpr int EXTRA_VERTICES = 1000;
	double timePerVertex = 0.00003; // In milliseconds, until something is known

	double GetMeshTime(size_t numVertices) {
		return double(numVertices + EXTRA_VERTICES) * timePerVertex;
	}

	size_t GetMaxVertices() {
		return std::clamp(int(BUILD_TIME * 0.8 / timePerVertex) - EXTRA_VERTICES, 1000, MAX_VERTICES);
	}

	// A single mesh can take much longer because Windows did something else
	void UpdateMeshTime(size_t numVertices, double time) {
		timePerVertex = std::clamp(time / double(numVertices + EXTRA_VERTICES), timePerVertex * 0.98, timePerVertex * 1.3);
	}

	void StopJob() {
		if (job.patch != NO_PATCH)
			patches[job.patch].numMissing = int(patches[job.patch].plants.size());
		job.patch = NO_PATCH;
		job.numRead = job.first = job.next = 0;
		job.isSorted = false;
		job.plants.clear();
		for (auto& mesh : job.meshes)
			graveyard.push_back(std::move(mesh));
		job.meshes.clear();
	}

	// It is tried again later
	void CancelJob(int pause) {
		patches[job.patch].changed = frame;
		nextSearch = frame + pause;
		StopJob();
	}

	// CStreaming::RemoveBuildingsNotInArea removes the models of all plants when a script moves the player into a building
	bool IsJobPossible() {
		return std::ranges::all_of(job.plants, [](const Plant& plant) { return IsFrom(*plant.model, plant.object); });
	}

	void StartMesh() {
		joined.Clear();
		materials.clear();
		++meshNumber;
		job.first = job.next;
	}

	void ReadPlant(const CEntity* plant) {
		slots[GetIndex(plant)].hadModel = plant->m_pRwObject != nullptr;
		const float distance = GetDrawDistance(plant);
		if (Model* const model = distance > switchDistance ? GetModel(plant) : nullptr)
			job.plants.push_back({ plant, model, plant->GetPosition(), distance });
	}

	// From the camera to the closest part of a patch
	float GetDistance(const Patch& patch) {
		return ((patch.min + patch.max) * 0.5f - CRenderer::ms_vecCameraPosition).Magnitude() - (patch.max - patch.min).Magnitude() * 0.5f;
	}

	// What is further away has to go if there is not enough memory
	bool MakeRoom() {
		int needed = 0;
		for (const Plant& plant : job.plants)
			needed += plant.model->numBytes;
		const float distance = GetDistance(patches[job.patch]);
		while (usedBytes + needed > MAX_BYTES) {
			int furthest = NO_PATCH;
			float maxDistance = distance + CELL_SIZE;
			for (int id = 1; id < int(patches.size()); ++id) {
				if (!patches[id].meshes.empty() && GetDistance(patches[id]) > maxDistance) {
					maxDistance = GetDistance(patches[id]);
					furthest = id;
				}
			}
			if (furthest == NO_PATCH)
				return false;
			RemoveMeshes(furthest);
		}
		return true;
	}

	// After all plants are read
	void SortPlants() {
		CVector min(NEVER, NEVER, NEVER), max(-NEVER, -NEVER, -NEVER);
		for (const Plant& plant : job.plants) {
			const CVector& p = plant.position;
			min = { (std::min)(min.x, p.x), (std::min)(min.y, p.y), (std::min)(min.z, p.z) };
			max = { (std::max)(max.x, p.x), (std::max)(max.y, p.y), (std::max)(max.z, p.z) };
		}
		job.center = (min + max) * 0.5f;
		job.radius = 0.0f;
		for (Plant& plant : job.plants) {
			const float radius = (plant.position - job.center).Magnitude();
			plant.key = PlantMesh::GetKey(plant.distance, radius);
			job.radius = (std::max)(job.radius, radius);
		}
		std::ranges::sort(job.plants, [](const Plant& a, const Plant& b) { return a.model->kind != b.model->kind ? a.model->kind < b.model->kind : a.key > b.key; });
		job.isSorted = true;
		StartMesh();
	}

	PlantMesh::Transform GetTransform(const CEntity* plant, const CVector& center) {
		const RwMatrix& matrix = RpAtomicGetFrame(plant->m_pRwAtomic)->modelling;
		PlantMesh::Transform transform = { ToPoint(matrix.right), ToPoint(matrix.up), ToPoint(matrix.at),
			{ matrix.pos.x - center.x, matrix.pos.y - center.y, matrix.pos.z - center.z } };
		const int kind = GetModelInfo(plant)->m_nFlags & 0x7800;
		if (kind == 0x800 || kind == 0x1000) // Trees and palms
			transform.at.x = transform.at.y = 0.0f; // CEntity::ModifyMatrixForTreeInWind changes it all the time
		return transform;
	}

	void AddPlant(const Plant& plant) {
		Model& model = *plant.model;
		if (std::exchange(model.usedIn, meshNumber) != meshNumber) {
			for (size_t i = 0; i < model.materials.size(); ++i) {
				const auto same = std::ranges::find_if(materials, [&](const RpMaterial* other) { return IsSameMaterial(model.materials[i], other); });
				model.mesh.parts[i].material = int(same - materials.begin());
				if (same == materials.end())
					materials.push_back(model.materials[i]);
			}
		}
		joined.Add(model.mesh, GetTransform(plant.object, job.center));
	}

	RpGeometry* CreateGeometry(float radius, int flags) {
		RpGeometry* const geometry = RpGeometryCreate(int(joined.positions.size()), 0, rpGEOMETRYPOSITIONS | rpGEOMETRYTEXTURED | rpGEOMETRYPRELIT | rpGEOMETRYNATIVE | flags);
		if (!geometry)
			return nullptr;
		geometry->morphTarget->boundingSphere = { {}, radius };
		geometry->mesh = _rpMeshHeaderCreate(sizeof(RpMeshHeader) + joined.numParts * sizeof(RpMesh));
		*geometry->mesh = { 0, RwUInt16(joined.numParts), RwUInt16(_rpMeshGetNextSerialNumber()), 0, 0 };
		auto* const parts = reinterpret_cast<RpMesh*>(geometry->mesh + 1);
		for (size_t i = 0; i < joined.numParts; ++i) {
			RpMaterial* const material = materials[joined.parts[i].material];
			_rpMaterialListAppendMaterial(&geometry->matList, material);
			parts[i] = { nullptr, joined.parts[i].corners.size(), material };
			geometry->mesh->totalIndicesInMesh += joined.parts[i].corners.size();
		}
		geometry->numTriangles = int(geometry->mesh->totalIndicesInMesh / 3);
		return geometry;
	}

	// The way of the game for a model that never changes: afterwards only the buffers of Direct3D are needed
	bool Instance(RpAtomic* atomic) {
		RpGeometry* const geometry = atomic->geometry;
		ExtraColors& extra = GetExtraColors(geometry);
		auto* const parts = reinterpret_cast<RpMesh*>(geometry->mesh + 1);
		const auto setData = [&](RwV3d* positions, RwTexCoords* texCoords, RwRGBA* day, RwRGBA* night) {
			geometry->morphTarget->verts = positions;
			geometry->texCoords[0] = texCoords;
			geometry->preLitLum = extra.day = day;
			extra.night = night;
			for (size_t i = 0; i < joined.numParts; ++i)
				parts[i].indices = positions ? joined.parts[i].corners.data() : nullptr;
		};

		geometry->flags &= ~rpGEOMETRYNATIVE;
		geometry->lockedSinceLastInst = 1;            // The engine sets it to 0 when it is done, and always returns success
		geometry->mesh->flags = rpMESHHEADERTRISTRIP; // Otherwise the engine sorts the triangles, that would take most of the time
		setData(reinterpret_cast<RwV3d*>(joined.positions.data()), reinterpret_cast<RwTexCoords*>(joined.texCoords.data()),
			reinterpret_cast<RwRGBA*>(HasNightColors() ? joined.night.data() : joined.day.data()), reinterpret_cast<RwRGBA*>(joined.night.data()));
		RpAtomicInstance(atomic);
		setData(nullptr, nullptr, nullptr, nullptr);
		geometry->mesh->flags = 0;
		if (geometry->lockedSinceLastInst != 0) {
			geometry->repEntry = nullptr; // It is already freed
			return false;
		}
		GetInstance(atomic)->primType = 4; // D3DPT_TRIANGLELIST
		return GetInstance(atomic)->indexBuffer != nullptr;
	}

	bool FinishMesh() {
		const double start = Milliseconds();
		const Plant& example = job.plants[job.first];
		auto mesh = std::make_unique<Mesh>();
		mesh->kind = example.model->kind;
		mesh->center = job.center;
		mesh->radius = joined.GetRadius() + MAX_SWAY;
		mesh->numParts = int(joined.numParts);
		mesh->numVertices = int(joined.positions.size());
		for (size_t i = 0; i < joined.numParts; ++i)
			mesh->numTriangles += int(joined.parts[i].corners.size() / 3);
		joined.CountTriangles(mesh->ends);
		for (size_t i = job.first; i < job.next; ++i)
			mesh->keys.push_back(job.plants[i].key);

		RpGeometry* const geometry = CreateGeometry(mesh->radius, mesh->kind.geometryFlags);
		if (!geometry)
			return false;
		mesh->atomic = RpAtomicClone(example.object->m_pRwAtomic);
		if (mesh->atomic)
			RpAtomicSetGeometry(mesh->atomic, geometry, 0);
		RpGeometryDestroy(geometry); // The atomic has its own reference
		if (!mesh->atomic)
			return false;
		RpAtomicSetRenderCallBack(mesh->atomic, AtomicDefaultRenderCallBack);
		if (!Instance(mesh->atomic))
			return false;

		UpdateMeshTime(joined.positions.size(), Milliseconds() - start);
		job.meshes.push_back(std::move(mesh));
		return true;
	}

	void FinishJob() {
		const int id = job.patch;
		const int numMissing = patches[id].numMissing; // New ones since the others were sorted
		RemoveMeshes(id);
		Patch& patch = patches[id];
		patch.changed = frame;
		patch.meshes = std::move(job.meshes);
		for (const auto& mesh : patch.meshes)
			usedBytes += mesh->NumBytes();
		ranges[id] = { job.center, job.radius };
		for (const Plant& plant : job.plants) {
			slots[GetIndex(plant.object)] = { plant.key, (unsigned short)id, true };
			ranges[id].maxKey = (std::max)(ranges[id].maxKey, plant.key);
		}
		job.meshes.clear();
		StopJob();
		patch.numMissing = numMissing;
	}

	bool HasNextPlant() {
		if (job.next >= job.plants.size())
			return false;
		const Model& model = *job.plants[job.next].model;
		return job.next == job.first || (model.kind == job.plants[job.first].model->kind && joined.HasRoom(model.mesh, GetMaxVertices()));
	}

	bool IsMeshComplete() {
		return job.first < job.next && !HasNextPlant();
	}

	void ContinueJob() {
		Patch& patch = patches[job.patch];
		if (job.numRead < patch.plants.size() && !job.isSorted)
			ReadPlant(patch.plants[job.numRead++]);
		else if (!job.isSorted) {
			SortPlants();
			patch.numMissing = 0;
			if (!MakeRoom())
				CancelJob(CALM_FRAMES);
		}
		else if (HasNextPlant())
			AddPlant(job.plants[job.next++]);
		else if (!IsMeshComplete())
			FinishJob();
		else if (FinishMesh())
			StartMesh();
		else
			CancelJob(PATIENCE);
	}

	// ---- What has to be built

	bool NeedsMesh(const Patch& patch, float distance) {
		const int age = int(frame - patch.changed);
		return patch.numMissing > 0 && age >= CALM_FRAMES && distance > switchDistance - REACH && distance < patch.maxDistance + REACH
			&& (patch.meshes.empty() || patch.numMissing * 4 >= int(patch.plants.size()) || age >= PATIENCE);
	}

	int FindNextPatch() {
		int next = NO_PATCH;
		float minDistance = NEVER;
		for (int id = 1; id < int(patches.size()); ++id) {
			const Patch& patch = patches[id];
			if (patch.plants.empty() || (patch.meshes.empty() && patch.numMissing == 0))
				continue;
			const float distance = GetDistance(patch);
			if (distance > patch.maxDistance + 2.0f * REACH)
				RemoveMeshes(id);
			else if (distance < minDistance && NeedsMesh(patch, distance)) {
				minDistance = distance;
				next = id;
			}
		}
		return next;
	}

	// The draw distance is shorter when there are too many objects
	bool IsOutdated(const CEntity* plant) {
		const Slot& slot = slots[GetIndex(plant)];
		return slot.key != -NEVER && PlantMesh::GetKey(GetDrawDistance(plant), (plant->GetPosition() - ranges[slot.patch].center).Magnitude()) < slot.key - 1.0f;
	}

	// Not all changes are reported by the game. Checks one patch per frame
	void CheckPatch() {
		static int id = 0;
		id = id + 1 < int(patches.size()) ? id + 1 : 1;
		if (id >= int(patches.size()) || id == job.patch)
			return;
		Patch& patch = patches[id];
		const int numPlants = int(patch.plants.size());
		int numMissing = 0;
		for (const CEntity* plant : patch.plants) {
			bool& hadModel = slots[GetIndex(plant)].hadModel;
			if (!hadModel && plant->m_pRwObject) { // The game gives them a new one when they can be seen
				hadModel = true;
				++numMissing;
			}
		}
		if (!patch.meshes.empty() && std::ranges::any_of(patch.plants, IsOutdated))
			numMissing = numPlants;
		if (numMissing > 0 && patch.numMissing < numPlants) {
			patch.numMissing = (std::min)(patch.numMissing + numMissing, numPlants);
			patch.changed = frame;
		}
	}

	// Everything can be seen from further away then, see ProcObjects. A mesh would keep these distances
	bool IsZooming() {
		return TheCamera.m_fLODDistMultiplier > CRenderer::ms_lodDistScale * 1.01f;
	}

	// What the next step needs at most
	double GetStepTime() {
		return IsMeshComplete() ? GetMeshTime(joined.positions.size()) : 0.03;
	}

	// Once per frame
	void Update() {
		const double start = Milliseconds();
		while (!graveyard.empty() && Milliseconds() - start < BUILD_TIME / 2)
			graveyard.pop_back(); // Nothing of the earlier frames is in the list of transparent objects anymore
		if (CGame::currArea != 0 || !AreColorsReady() || IsZooming())
			return;
		CheckPatch();
		if (!IsJobPossible())
			CancelJob(CALM_FRAMES);
		do {
			if (job.patch == NO_PATCH) {
				if (int(frame - nextSearch) < 0)
					return;
				job.patch = FindNextPatch();
				if (job.patch == NO_PATCH) {
					nextSearch = frame + CALM_FRAMES / 4;
					return;
				}
			}
			ContinueJob();
		} while (Milliseconds() - start + GetStepTime() < BUILD_TIME);
	}

	// ---- Objects come and go

	void Add(const CEntity* object) {
		if (object->m_nType != ENTITY_TYPE_BUILDING || object->bUnderwater || object->m_nAreaCode != 0)
			return;
		const unsigned index = GetIndex(object);
		if (index >= slots.size())
			slots.resize(CPools::ms_pBuildingPool->m_nSize);
		slots[index] = {};

		const CVector& p = object->GetPosition();
		const int place = GetPlace(p);
		const auto known = patchAt.find(place);
		Patch& patch = patches[known != patchAt.end() ? known->second : AddPatch(place)];
		patch.plants.push_back(object);
		patch.min = { (std::min)(patch.min.x, p.x), (std::min)(patch.min.y, p.y), (std::min)(patch.min.z, p.z) };
		patch.max = { (std::max)(patch.max.x, p.x), (std::max)(patch.max.y, p.y), (std::max)(patch.max.z, p.z) };
		patch.maxDistance = (std::max)(patch.maxDistance, GetDrawDistance(object));
		patch.changed = frame;
		++patch.numMissing;
	}

	void Remove(const CEntity* object) {
		const auto known = object->m_nType == ENTITY_TYPE_BUILDING ? patchAt.find(GetPlace(object->GetPosition())) : patchAt.end();
		if (known == patchAt.end())
			return;
		const int id = known->second;
		Patch& patch = patches[id];
		const auto plant = std::ranges::find(patch.plants, object);
		if (plant == patch.plants.end())
			return;

		if (job.patch == id)
			StopJob();
		if (slots[GetIndex(object)].key != -NEVER)
			RemoveMeshes(id);
		*plant = patch.plants.back();
		patch.plants.pop_back();
		patch.numMissing = (std::min)(patch.numMissing, int(patch.plants.size()));
		patch.changed = frame;
		if (patch.plants.empty()) {
			RemoveMeshes(id);
			patchAt.erase(known);
			unusedPatches.push_back(id);
		}
	}

	using WorldFunction = void(__cdecl*)(CEntity*);
	WorldFunction originalAdd, originalRemove;
	bool isOn = false;

	void __cdecl AddToWorld(CEntity* object) {
		originalAdd(object);
		if (isOn)
			Add(object);
	}

	void __cdecl RemoveFromWorld(CEntity* object) {
		if (isOn)
			Remove(object);
		originalRemove(object);
	}

	// ---- Every scan of the renderer

	bool isScanning = false; // From the first object to AddVisible. Others than the renderer change the scan code of the game too

	// In the morning and in the evening the game mixes the colors, and draws all plants itself
	void UpdateColors() {
		const float now = *reinterpret_cast<const float*>(0x8D12C0);
		if (hasNightShader || balance == now)
			return;
		balance = now;
		StopJob();
		for (int id = 1; id < int(patches.size()); ++id)
			RemoveMeshes(id);
	}

	void StartScan() {
		isScanning = true;
		UpdateColors();
		const bool isOutside = CGame::currArea == 0 && CRenderer::ms_bRenderOutsideTunnels; // Otherwise the game draws no plants
		for (size_t id = 0; id < ranges.size(); ++id) {
			Range& range = ranges[id];
			if (range.maxKey == -NEVER)
				continue;
			const float distance = (range.center - CRenderer::ms_vecCameraPosition).Magnitude();
			const float start = range.isMerged ? switchDistance - KEEP_DISTANCE : switchDistance;
			range.isMerged = isOutside && distance - range.radius >= start && distance <= range.maxKey;
			cuts[id] = range.isMerged ? distance : NEVER;
		}
	}

	bool IsReplaced(const CEntity* object) {
		if (!isScanning)
			StartScan();
		if (object->m_nType != ENTITY_TYPE_BUILDING)
			return false;
		const unsigned index = GetIndex(object);
		return index < slots.size() && slots[index].key >= cuts[slots[index].patch];
	}

	// All meshes use this one, each while it is drawn. A new one takes up to 0.3 ms, because the game has so many
	RwFrame* sharedFrame = nullptr;

	// Does the same as CRenderer::RenderOneNonRoad, for plants outside of buildings
	void __cdecl Draw(void* object, float) {
		const Mesh& mesh = *static_cast<const Mesh*>(object);
		RxD3D9ResEntryHeader* const header = GetInstance(mesh.atomic);
		auto* const parts = reinterpret_cast<RxD3D9InstanceData*>(header + 1);
		const int* const ends = &mesh.ends[size_t(mesh.numDrawn - 1) * mesh.numParts];
		header->numMeshes = 0;
		for (int i = 0; i < mesh.numParts && ends[i] > 0; ++i) {
			parts[i].numPrimitives = ends[i];
			++header->numMeshes;
		}

		RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTIONREF, reinterpret_cast<void*>(mesh.kind.isDrawnLast ? 100 : 140));
		if (!mesh.kind.isBackfaceCulled)
			RwRenderStateSet(rwRENDERSTATECULLMODE, reinterpret_cast<void*>(rwCULLMODECULLNONE));
		const bool hasVisionEffect = plugin::CallAndReturn<bool, 0x7034F0>(); // CPostEffects::IsVisionFXActive
		if (hasVisionEffect) {
			plugin::Call<0x7012E0>(); // NightVisionSetLights
			if (*reinterpret_cast<const bool*>(0xC402B9))
				plugin::Call<0x701430>(); // InfraredVisionSetLightsForDefaultObjects
			plugin::Call<0x7034B0>(); // FilterFX_StoreAndSetDayNightBalance
		}
		sharedFrame->modelling.pos = { mesh.center.x, mesh.center.y, mesh.center.z };
		RwMatrixUpdate(&sharedFrame->modelling);
		RpAtomicSetFrame(mesh.atomic, sharedFrame);
		AtomicDefaultRenderCallBack(mesh.atomic);
		RpAtomicSetFrame(mesh.atomic, nullptr);
		if (hasVisionEffect)
			plugin::Call<0x7034D0>(); // FilterFX_RestoreDayNightBalance
		if (!mesh.kind.isBackfaceCulled)
			RwRenderStateSet(rwRENDERSTATECULLMODE, reinterpret_cast<void*>(rwCULLMODECULLBACK));
	}

	// The list of the game has a fixed size. Added memory is never freed, the game keeps it in its list until it exits
	void AddFreeLinks() {
		struct Link {
			void* data[3];
			Link* previous;
			Link* next;
		};
		Link* const head = reinterpret_cast<Link*>(0xC88120 + 0x28);
		if (head->next != head + 1)
			return;
		constexpr int CHUNK = 64;
		auto* const links = static_cast<Link*>(calloc(CHUNK, sizeof(Link)));
		for (int i = 0; links && i < CHUNK; ++i) {
			links[i].previous = head;
			links[i].next = head->next;
			head->next->previous = &links[i];
			head->next = &links[i];
		}
	}

	// Like CEntity::GetIsOnScreen and CEntity::IsEntityOccluded
	bool IsVisible(const Mesh& mesh) {
		return TheCamera.IsSphereVisible(mesh.center, mesh.radius) && !plugin::CallAndReturn<bool, 0x7200B0>(mesh.center, mesh.radius); // COcclusion::IsPositionOccluded
	}

	void AddVisible() {
		if (!isScanning)
			StartScan(); // There were no procedural objects
		isScanning = false;

		for (size_t id = 0; id < ranges.size(); ++id) {
			if (!ranges[id].isMerged)
				continue;
			for (const auto& mesh : patches[id].meshes) {
				if (mesh->keys.front() < cuts[id] || !IsVisible(*mesh))
					continue;
				mesh->numDrawn = int(PlantMesh::CountDrawn(mesh->keys, cuts[id]));
				AddFreeLinks();
				plugin::CallAndReturn<bool, 0x733DD0>(mesh.get(), cuts[id], Draw); // CVisibilityPlugins::InsertObjectIntoSortedList
			}
		}

		// SkyGfx lets the game scan twice per frame
		static unsigned lastFrame = 0;
		if (std::exchange(lastFrame, CTimer::m_FrameCounter) != CTimer::m_FrameCounter) {
			++frame;
			Update();
		}
	}

	// ---- Setup

	// Forgets everything, and starts again with the objects that exist
	void Reset() {
		StopJob();
		patches.clear();
		ranges.clear();
		cuts.clear();
		unusedPatches.clear();
		patchAt.clear();
		slots.clear();
		graveyard.clear();
		usedBytes = 0;
		if (!isOn)
			return;
		if (!sharedFrame)
			sharedFrame = RwFrameCreate();
		patches.emplace_back(); // NO_PATCH
		ranges.emplace_back();
		cuts.push_back(NEVER);
		for (int line = 0; line < numSurfaceInfos; ++line) {
			for (const ProcObjectItem* item = FirstObject(line); item; item = item->next)
				Add(item->object);
		}
	}

	bool HookWorld() {
		constexpr uintptr_t ADD = 0x5A3775, REMOVE[] = { 0x5A3FE2, 0x5A32A2 };
		const auto getFunction = [](uintptr_t call) {
			return injector::ReadMemory<uint8_t>(call, true) == 0xE8 ? reinterpret_cast<WorldFunction>(injector::GetBranchDestination(call, true).as_int()) : nullptr;
		};
		if (originalAdd)
			return true;
		if (!getFunction(ADD) || !getFunction(REMOVE[0]) || getFunction(REMOVE[0]) != getFunction(REMOVE[1]))
			return false;
		originalAdd = getFunction(ADD);
		originalRemove = getFunction(REMOVE[0]);
		injector::MakeCALL(ADD, AddToWorld, true);
		for (uintptr_t call : REMOVE)
			injector::MakeCALL(call, RemoveFromWorld, true);
		return true;
	}

	// SkyGfx mixes the colors of day and night in its shader, and turns off the function of the game which does that on the CPU:
	// CCustomBuildingDNPipeline::PreRenderUpdate
	bool HasNightShader() {
		return injector::ReadMemory<uint8_t>(0x5D7200, true) == 0xC3;
	}
}

void FarPlants::Setup() {
	const bool wasOn = isOn;
	isOn = MixSets::G_ProcObjMergeDist >= 0.0f && RendererHooks::drawDistance;
	if (MixSets::G_ProcObjMergeDist >= 0.0f && !isOn)
		MixSets::lg << "ProcObjMergeDist is ignored, it only works with ProcObjDrawDist" << "\n";
	if (!isOn && !wasOn)
		return;
	if (isOn && !(HookWorld() && RendererHooks::HookVisibility() && RendererHooks::HookScan())) {
		MixSets::lg << "ProcObjMergeDist is ignored, another mod already changes the procedural objects or the renderer" << "\n";
		isOn = false;
	}
	hasNightShader = HasNightShader();
	switchDistance = (std::max)(MixSets::G_ProcObjMergeDist, MIN_SWITCH_DISTANCE);
	RendererHooks::isReplaced = isOn ? IsReplaced : nullptr;
	RendererHooks::addVisible = isOn ? AddVisible : nullptr;
	Reset();
}
