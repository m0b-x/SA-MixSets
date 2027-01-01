#include "FastGrass.h"
#include "CTimer.h"
#include "GamePatch.h"
#include "GrassBatch.h"
#include "MixSets.h"
#include "RenderWare.h"
#include <bit>
#include <unordered_map>

using namespace GrassBatch;

namespace {
	constexpr size_t MAX_TUFTS = 32;              // Per model. Fewer if the original model is a large one
	constexpr int MAX_VERTICES = 4096;            // Per model
	constexpr size_t MAX_MODEL_MEMORY = 28 << 20; // Together with the other one below 32 MB
	constexpr size_t MAX_TUFT_MEMORY = 7 << 19;   // 3.5 MB, about 100,000 tufts
	constexpr float MAX_ERROR = 6.0f / 1080.0f;   // In the strongest wind, of the height of the screen. Half of the vertices have less than a third of it
	constexpr double BUILD_SHARE = 0.015;         // Of the time. A new model takes about 150 microseconds
	constexpr float ORIGINAL_DISTANCE = 100.0f;   // Further away there is only grass with a higher MaxGrassDist, and it fades over 20
	constexpr uint32_t REUSE_AFTER = 60;          // Frames, as long as there is memory for another model
	constexpr uint32_t FORGET_AFTER = 10000;      // Milliseconds

	// ---- Structures of the game which aren't in the SDK

	// PPTriPlant, one kind of grass on one triangle of the ground
	struct TrianglePlants {
		Point corners[3];
		Point center;
		uint16_t model, count;
		float width, height;
		RwTexture* texture;
		RwRGBA color;
		uint8_t intensity, intensityVariation;
		float seed;
		float widthVariation, heightVariation;
		float bending, bendingVariation;
	};
	static_assert(offsetof(TrianglePlants, count) == 0x32 && offsetof(TrianglePlants, seed) == 0x48 && sizeof(TrianglePlants) == 0x5C);
	static_assert(sizeof(Point) == sizeof(RwV3d));

	const float& windBending = *reinterpret_cast<float*>(0xC02DB8);   // CGrassRenderer
	const float& closeDistance = *reinterpret_cast<float*>(0xC02DBC);
	const Point& cameraPosition = *reinterpret_cast<Point*>(0xC02DDC);
	const float& weatherWind = *reinterpret_cast<float*>(0xC812F0);

	// The largest windBending in this weather, see CPlantMgr::CalculateWindBending 0x5DB3D0
	float StrongestWind() { return weatherWind < 0.2f ? 0.005f : weatherWind < 0.5f ? 0.008f : weatherWind * 0.03f; }

	// The same test that the game makes for the triangle, also for mirrors
	bool IsVisible(const Point& center, float radius) { return plugin::CallMethodAndReturn<bool, 0x420D40>(0xB6F028, &center, radius); }

	// While this exists, new models don't get into a large vertex buffer together. See FastGrass.h
	struct OwnBuffer {
		static inline uint32_t& bufferSize = *reinterpret_cast<uint32_t*>(0x8E2414); // At least. The model itself can be larger
		const uint32_t originalSize = std::exchange(bufferSize, 1);
		~OwnBuffer() { bufferSize = originalSize; }
	};

	float Random() { return float(plugin::CallAndReturn<int, 0x821B1E>()) * 3.051851e-05f; } // 0-1, from rand of the game

	double Microseconds() {
		static const double perTick = [] {
			LARGE_INTEGER frequency;
			QueryPerformanceFrequency(&frequency);
			return 1e6 / double(frequency.QuadPart);
		}();
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		return double(now.QuadPart) * perTick;
	}

	// The savegame sets the number of the frame and the time, so they can also be lower than before. Then everything is old
	uint32_t Age(uint32_t lastFrame) { return CTimer::m_FrameCounter - lastFrame; }

	// ---- Models

	struct Group;

	struct Model {
		RpGeometry* geometry;
		const RpMaterial* material; // Of the original model. It is used here too, so it can't be freed
		std::vector<uint16_t> vertexOrder; // The vertices of one tuft in the original model
		Group* group = nullptr;
		uint32_t lastFrame = 0;
	};

	// Tufts next to each other
	struct Group {
		size_t first, count;
		Point center;
		float radius;
		Model* model = nullptr;
		WindFit wind;
		float windError = -1.0f; // Negative = not known yet
		bool isFar = false;      // Only a higher MaxGrassDist has it
	};

	std::vector<std::unique_ptr<Model>> models;
	size_t modelMemory = 0;

	double buildTime = 0.0, maxBuildTime = 0.0; // Microseconds in this frame, for everything that is new
	bool isWaiting = false, wasWaiting = false; // Close tufts for their model, in this frame and in the last one

	// Direct3D has a copy of everything
	size_t MemoryOf(size_t vertices, size_t triangles, size_t texCoordSets) { return vertices * 2 * (16 + 8 * texCoordSets) + triangles * 20 + 512; }
	size_t MemoryOf(const RpGeometry* geometry) { return MemoryOf(geometry->numVertices, geometry->numTriangles, geometry->numTexCoordSets); }

	RpMesh& FirstMesh(const RpGeometry* geometry) {
		RpMeshHeader* const header = geometry->mesh;
		return *reinterpret_cast<RpMesh*>(reinterpret_cast<uint8_t*>(header + 1) + header->firstMeshOffset);
	}

	// The models of the game are simple, but mods can have others
	bool IsSupported(const RpGeometry* geometry) {
		return geometry && geometry->mesh && geometry->mesh->numMeshes == 1 && geometry->matList.numMaterials == 1 && geometry->numMorphTargets == 1
			&& geometry->numVertices > 0 && geometry->numTriangles > 0 && geometry->numVertices * 4 <= MAX_VERTICES && !(geometry->flags & (rpGEOMETRYNORMALS | rpGEOMETRYNATIVE));
	}

	size_t TuftsPerModel(const RpGeometry* source) { return (std::min)(MAX_TUFTS, size_t(MAX_VERTICES / source->numVertices)); }

	std::vector<uint16_t> TrianglesOf(const RpGeometry* source) {
		const RpMesh& mesh = FirstMesh(source);
		const std::span<const uint16_t> indices(mesh.indices, mesh.numIndices);
		return source->mesh->flags & rpMESHHEADERTRISTRIP ? StripToTriangles(indices) : std::vector<uint16_t>(indices.begin(), indices.end());
	}

	// Copies of the original model. Only the places of the vertices are missing.
	// They are transparent, so the order of the triangles matters. RenderWare sorts them by the numbers of their vertices (0x756C69)
	RpGeometry* CreateGeometry(const RpGeometry* source, std::span<const uint16_t> indices, std::span<const uint16_t> vertexOrder) {
		const int vertices = int(vertexOrder.size()), faces = int(indices.size() / 3), count = int(TuftsPerModel(source));
		const RwUInt32 format = (source->flags & 0xFF & ~rpGEOMETRYTRISTRIP) | rpGEOMETRYTEXCOORDSETS(source->numTexCoordSets);
		RpGeometry* const geometry = RpGeometryCreate(vertices * count, faces * count, format);
		if (!geometry)
			return nullptr;

		std::fill_n(geometry->morphTarget->verts, geometry->numVertices, RwV3d{});
		for (int i = 0; i < geometry->numVertices; ++i) {
			const int original = vertexOrder[i % vertices];
			if (source->preLitLum)
				geometry->preLitLum[i] = source->preLitLum[original];
			for (int set = 0; set < source->numTexCoordSets; ++set)
				geometry->texCoords[set][i] = source->texCoords[set][original];
		}
		for (int i = 0; i < geometry->numTriangles; ++i) {
			const int firstVertex = i / faces * vertices;
			const auto vertex = [&](int corner) { return RwUInt16(firstVertex + (std::ranges::find(vertexOrder, indices[i % faces * 3 + corner]) - vertexOrder.begin())); };
			RpGeometryTriangleSetVertexIndices(geometry, &geometry->triangles[i], vertex(0), vertex(1), vertex(2));
			RpGeometryTriangleSetMaterial(geometry, &geometry->triangles[i], FirstMesh(source).material);
		}
		RpGeometryUnlock(geometry);
		if (!geometry->mesh || geometry->mesh->numMeshes != 1 || FirstMesh(geometry).numIndices != indices.size() * count) {
			RpGeometryDestroy(geometry);
			return nullptr;
		}
		return geometry;
	}

	void Destroy(Model& model) {
		if (model.group)
			model.group->model = nullptr;
		modelMemory -= MemoryOf(model.geometry);
		RpGeometryDestroy(model.geometry);
	}

	// The one of the furthest group which is only there with a higher MaxGrassDist
	Model* FindFarModel(const RpMaterial* material) {
		Model* furthest = nullptr;
		for (const std::unique_ptr<Model>& model : models) {
			if (model->material == material && model->group && model->group->isFar
				&& (!furthest || Distance(model->group->center, cameraPosition) > Distance(furthest->group->center, cameraPosition)))
				furthest = model.get();
		}
		return furthest;
	}

	// One which nobody needs at the moment, or a new one. Null if there is no memory left
	Model* FindModel(const RpGeometry* source, bool isFar) {
		const RpMaterial* const material = FirstMesh(source).material;
		Model* oldest = nullptr;
		std::unique_ptr<Model>* oldestOther = nullptr; // For another kind of grass
		for (std::unique_ptr<Model>& model : models) {
			if (model->material == material) {
				if (!oldest || Age(model->lastFrame) > Age(oldest->lastFrame))
					oldest = model.get();
			}
			else if (!oldestOther || Age(model->lastFrame) > Age((*oldestOther)->lastFrame))
				oldestOther = &model;
		}

		const size_t count = TuftsPerModel(source), memory = MemoryOf(source->numVertices * count, source->numTriangles * count, source->numTexCoordSets);
		const bool hasMemory = modelMemory + memory <= MAX_MODEL_MEMORY;
		if (oldest && Age(oldest->lastFrame) > (hasMemory ? REUSE_AFTER : 1))
			return oldest;
		if (!hasMemory) {
			if (!oldestOther || Age((*oldestOther)->lastFrame) <= REUSE_AFTER)
				return isFar ? nullptr : FindFarModel(material);
			Destroy(**oldestOther);
			std::swap(*oldestOther, models.back());
			models.pop_back();
			if (modelMemory + memory > MAX_MODEL_MEMORY)
				return nullptr; // The next one in the next frame
		}

		const std::vector<uint16_t> indices = TrianglesOf(source), vertexOrder = VertexOrder(indices);
		RpGeometry* const geometry = CreateGeometry(source, indices, vertexOrder);
		if (!geometry)
			return nullptr;
		modelMemory += MemoryOf(geometry);
		return models.emplace_back(std::make_unique<Model>(geometry, material, vertexOrder)).get();
	}

	// ---- Triangles

	// Everything that the tufts depend on, as bits
	struct Key {
		uint32_t values[17];
		bool operator==(const Key&) const = default;
	};

	struct HashKey {
		size_t operator()(const Key& key) const {
			uint32_t hash = 0;
			for (uint32_t value : key.values)
				hash = (std::rotl(hash, 5) ^ value) * 0x9E3779B1u;
			return hash;
		}
	};

	struct Triangle {
		std::vector<Tuft> tufts;
		std::vector<Group> groups;
		float modelRadius = 0.0f; // Of a tuft, without its scale
		uint32_t lastTime = 0;
	};

	using Triangles = std::unordered_map<Key, Triangle, HashKey>;
	Triangles triangles;
	std::vector<Triangles::node_type> spareTriangles; // To use their memory again
	size_t triangleMemory = 0; // Also of the spare ones

	// With the node in the list
	size_t MemoryOf(const Triangle& triangle) {
		return triangle.tufts.capacity() * sizeof(Tuft) + triangle.groups.capacity() * sizeof(Group) + sizeof(Triangles::value_type) + 64;
	}

	void Clear(Triangle& triangle) {
		for (Group& group : triangle.groups) {
			if (group.model) {
				group.model->lastFrame = CTimer::m_FrameCounter - REUSE_AFTER - 1;
				group.model->group = nullptr;
			}
		}
		triangle.tufts.clear();
		triangle.groups.clear();
	}

	void ForgetOldTriangles() {
		for (auto i = triangles.begin(); i != triangles.end();) {
			const auto next = std::next(i);
			if (CTimer::m_snTimeInMilliseconds - i->second.lastTime > FORGET_AFTER) {
				Clear(i->second);
				spareTriangles.push_back(triangles.extract(i));
			}
			i = next;
		}
	}

	void FreeSpareTriangles() {
		for (const Triangles::node_type& node : spareTriangles)
			triangleMemory -= MemoryOf(node.mapped());
		spareTriangles.clear();
	}

	void FreeAll() {
		for (const std::unique_ptr<Model>& model : models)
			Destroy(*model);
		models.clear();
		triangles.clear();
		spareTriangles.clear();
		triangleMemory = 0;
	}

	Triangle* AddTriangle(const Key& key) {
		if (spareTriangles.empty()) {
			Triangle& triangle = triangles[key];
			triangleMemory += MemoryOf(triangle);
			return &triangle;
		}
		Triangles::node_type node = std::move(spareTriangles.back());
		spareTriangles.pop_back();
		node.key() = key;
		return &triangles.insert(std::move(node)).position->second;
	}

	// The game has set the seed, and the first number is already known
	void MakeTufts(const TrianglePlants& plants, float firstRandom, std::vector<Tuft>& tufts) {
		const Variation variation = { plants.width, plants.widthVariation, plants.height, plants.heightVariation, plants.bendingVariation };
		bool isFirst = true;
		tufts.reserve(plants.count);
		for (int i = 0; i < plants.count; ++i) {
			tufts.push_back(MakeTuft(plants.corners[0], plants.corners[1], plants.corners[2], variation,
				[&] { return std::exchange(isFirst, false) ? firstRandom : Random(); }));
		}
	}

	// Null if there are already too many. The first random number shows which seed was used, SkyGfx can change that
	Triangle* FindTriangle(const TrianglePlants& plants, float firstRandom, const RpGeometry* source) {
		Key key;
		std::memcpy(key.values, plants.corners, sizeof(plants.corners));
		const float values[] = { plants.width, plants.height, plants.widthVariation, plants.heightVariation, plants.bendingVariation, firstRandom };
		std::memcpy(key.values + 9, values, sizeof(values));
		key.values[15] = reinterpret_cast<uint32_t>(FirstMesh(source).material);
		key.values[16] = plants.count;

		const auto known = triangles.find(key);
		if (known != triangles.end())
			return &known->second;
		if (triangleMemory + plants.count * sizeof(Tuft) > MAX_TUFT_MEMORY)
			FreeSpareTriangles();
		if (triangleMemory + plants.count * sizeof(Tuft) > MAX_TUFT_MEMORY)
			return nullptr;

		const double start = Microseconds();
		Triangle& triangle = *AddTriangle(key);
		triangleMemory -= MemoryOf(triangle);
		MakeTufts(plants, firstRandom, triangle.tufts);
		triangle.modelRadius = 0.0f;
		for (const RwV3d& vertex : std::span<const RwV3d>(source->morphTarget->verts, source->numVertices))
			triangle.modelRadius = (std::max)(triangle.modelRadius, Distance({ vertex.x, vertex.y, vertex.z }, {}));

		static Splitter splitter;
		splitter.Split(triangle.tufts, TuftsPerModel(source), [&](size_t first, size_t count) {
			Group group = { first, count, {}, 0.0f };
			const std::span<const Tuft> tufts(triangle.tufts.data() + first, count);
			for (const Tuft& tuft : tufts) {
				group.center.x += tuft.position.x / float(count);
				group.center.y += tuft.position.y / float(count);
				group.center.z += tuft.position.z / float(count);
			}
			for (const Tuft& tuft : tufts)
				group.radius = (std::max)(group.radius, Distance(tuft.position, group.center));
			triangle.groups.push_back(group);
		});
		triangleMemory += MemoryOf(triangle);
		buildTime += Microseconds() - start;
		return &triangle;
	}

	struct Vertices {
		std::vector<Point> points;    // Around the center of the group
		std::vector<float> movements; // In the wind
		float radius;
	};

	const Vertices& FindVertices(const Group& group, std::span<const Tuft> tufts, const RpGeometry* source) {
		static Vertices result;
		result.points.clear();
		result.movements.clear();
		result.radius = 0.0f;
		for (const Tuft& tuft : tufts) {
			const Point base = { tuft.position.x - group.center.x, tuft.position.y - group.center.y, tuft.position.z - group.center.z };
			for (const RwV3d& vertex : std::span<const RwV3d>(source->morphTarget->verts, source->numVertices)) {
				const Point point = { base.x + vertex.x * tuft.width, base.y + vertex.y * tuft.width, base.z + vertex.z * tuft.height };
				result.points.push_back(point);
				result.movements.push_back(tuft.bending * vertex.z);
				result.radius = (std::max)(result.radius, Distance(point, {}));
			}
		}
		return result;
	}

	// Gives the group a model with its tufts
	void Build(Group& group, std::span<const Tuft> tufts, const RpGeometry* source) {
		Model* const model = FindModel(source, group.isFar);
		if (!model) {
			buildTime = maxBuildTime; // No need to look again in this frame
			return;
		}
		if (model->group)
			model->group->model = nullptr;
		model->group = &group;
		group.model = model;

		// The next time it is drawn, RenderWare copies them into the vertex buffer that exists already
		const Vertices& vertices = FindVertices(group, tufts, source);
		RpGeometry* const geometry = model->geometry;
		RpGeometryLock(geometry, rpGEOMETRYLOCKVERTICES);
		RpMorphTarget& target = *geometry->morphTarget;
		RwV3d* vertex = target.verts;
		for (size_t firstOfTuft = 0; firstOfTuft < vertices.points.size(); firstOfTuft += source->numVertices) {
			for (uint16_t original : model->vertexOrder) {
				const Point& point = vertices.points[firstOfTuft + original];
				*vertex++ = { point.x, point.y, point.z };
			}
		}
		std::fill(vertex, target.verts + geometry->numVertices, RwV3d{}); // Without surface, nothing is drawn there
		target.boundingSphere = { {}, vertices.radius };
		RpGeometryUnlock(geometry);
	}

	// ---- Drawing

	// Right, up and at of the matrix, like the game does it for one tuft
	void Move(RwFrame* frame, const Point& position, const Point& right, const Point& up, const Point& at) {
		const RwV3d translation = { position.x, position.y, position.z };
		RwFrameTranslate(frame, &translation, rwCOMBINEREPLACE); // Also tells the atomic that it has moved
		RwMatrix& matrix = frame->modelling;
		matrix.right = { right.x, right.y, right.z };
		matrix.up = { up.x, up.y, up.z };
		matrix.at = { at.x, at.y, at.z };
		RwMatrixUpdate(&matrix);
	}

	void DrawTufts(RpAtomic* atomic, std::span<const Tuft> tufts, float wind) {
		for (const Tuft& tuft : tufts) {
			if (Distance(tuft.position, cameraPosition) < closeDistance - 2.0f)
				continue;
			const float bend = tuft.bending * wind;
			Move(RpAtomicGetFrame(atomic), tuft.position, { tuft.width, 0, 0 }, { 0, tuft.width, 0 }, { bend, bend, tuft.height });
			atomic->renderCallBack(atomic);
		}
	}

	// With the atomic of the original model: its pipeline and callback can come from other mods
	void DrawModel(RpAtomic* atomic, const Group& group, float wind) {
		const WindFit& fit = group.wind;
		const Point position = { group.center.x + wind * fit.base, group.center.y + wind * fit.base, group.center.z };
		Move(RpAtomicGetFrame(atomic), position, { 1.0f + wind * fit.perX, wind * fit.perX, 0 }, { wind * fit.perY, 1.0f + wind * fit.perY, 0 },
			{ wind * fit.perZ, wind * fit.perZ, 1.0f });

		RpGeometry* const geometry = atomic->geometry;
		const RwSphere sphere = atomic->boundingSphere;
		const RwInt32 flags = atomic->interpolator.flags;
		atomic->geometry = group.model->geometry;
		atomic->boundingSphere = atomic->geometry->morphTarget->boundingSphere;
		{
			const OwnBuffer ownBuffer;
			atomic->renderCallBack(atomic);
		}
		atomic->geometry = geometry;
		atomic->boundingSphere = sphere;
		atomic->interpolator.flags = flags;
		group.model->lastFrame = CTimer::m_FrameCounter;
	}

	// Strongest: of this weather, it decides if the model looks the same. So that only changes when the camera moves, and not with every gust
	void DrawGroup(RpAtomic* atomic, Group& group, const Triangle& triangle, float wind, float strongestWind, float tuftRadius, bool isFarTriangle) {
		if (!IsVisible(group.center, group.radius + tuftRadius))
			return;
		const std::span<const Tuft> tufts(triangle.tufts.data() + group.first, group.count);
		const float distance = Distance(group.center, cameraPosition) - group.radius;
		if (distance < (std::max)(closeDistance - 2.0f, 0.5f))
			return DrawTufts(atomic, tufts, wind);

		const bool isFar = group.isFar = isFarTriangle && distance > ORIGINAL_DISTANCE; // A large triangle also has close tufts
		const float screenHeight = 2.0f * (*static_cast<RwCamera**>(RwEngineInstance))->viewWindow.y * distance;
		const float maxError = MAX_ERROR * screenHeight;
		auto looksTheSame = [&] { return group.windError >= 0.0f && (isFar || group.windError * strongestWind <= maxError); };

		const bool needsTime = group.windError < 0.0f || (!group.model && looksTheSame());
		const bool hasTime = buildTime < maxBuildTime && !(isFar && wasWaiting);
		isWaiting = isWaiting || (needsTime && !hasTime && !isFar);
		const double start = needsTime && hasTime ? Microseconds() : 0.0;
		if (needsTime && hasTime) {
			if (group.windError < 0.0f) {
				const Vertices& vertices = FindVertices(group, tufts, atomic->geometry);
				group.wind = WindFit::Find(vertices.points, vertices.movements);
				group.windError = group.wind.Error(vertices.points, vertices.movements);
			}
			if (looksTheSame())
				Build(group, tufts, atomic->geometry);
		}

		if (group.model && looksTheSame())
			DrawModel(atomic, group, wind);
		else if (!isFar)
			DrawTufts(atomic, tufts, wind);

		if (needsTime && hasTime) // The first time it is drawn belongs to it
			buildTime += Microseconds() - start;
	}

	void OnNewFrame() {
		static uint32_t lastFrame = 0;
		if (lastFrame == CTimer::m_FrameCounter)
			return;
		lastFrame = CTimer::m_FrameCounter;
		static double lastStart = 0.0;
		const double start = Microseconds();
		maxBuildTime = std::clamp((start - std::exchange(lastStart, start)) * BUILD_SHARE, 100.0, 1000.0);
		buildTime = 0.0;
		wasWaiting = std::exchange(isWaiting, false);
		if (lastFrame % 64 == 0)
			ForgetOldTriangles();
	}

	void __cdecl DrawTriangle(TrianglePlants* plants, RpAtomic* atomic) {
		OnNewFrame();
		if (!IsSupported(atomic->geometry))
			return; // The original loop does it

		const float wind = windBending * plants->bending;
		const bool isFar = Distance(plants->center, cameraPosition) > ORIGINAL_DISTANCE + 20.0f;
		const float firstRandom = Random();
		if (Triangle* const triangle = FindTriangle(*plants, firstRandom, atomic->geometry)) {
			triangle->lastTime = CTimer::m_snTimeInMilliseconds;
			const float strongestWind = (std::max)(StrongestWind(), std::fabs(windBending)) * std::fabs(plants->bending);
			const float scale = (std::max)(plants->width + plants->widthVariation, plants->height + plants->heightVariation);
			const float tuftRadius = triangle->modelRadius * (scale + 1.5f * strongestWind * (1.0f + plants->bendingVariation));
			for (Group& group : triangle->groups)
				DrawGroup(atomic, group, *triangle, wind, strongestWind, tuftRadius, isFar);
		}
		else if (!isFar) {
			static std::vector<Tuft> tufts;
			tufts.clear();
			MakeTufts(*plants, firstRandom, tufts);
			DrawTufts(atomic, tufts, wind);
		}
		plants->count = 0; // Nothing left for the original loop
	}

	// Replaces a call of RpGeometryForAllMaterials. The original code keeps the triangle in esi and the atomic in ebx
	__declspec(naked) void AfterMaterials() {
		__asm {
			push [esp + 0xC]
			push [esp + 0xC]
			push [esp + 0xC]
			mov eax, 0x74C790
			call eax
			add esp, 0xC
			push ebx
			push esi
			call DrawTriangle
			add esp, 8
			ret
		}
	}

	std::vector<uint8_t> CallTo(uintptr_t address, void (*function)()) {
		const uint32_t offset = reinterpret_cast<uintptr_t>(function) - (address + 5);
		return { 0xE8, uint8_t(offset), uint8_t(offset >> 8), uint8_t(offset >> 16), uint8_t(offset >> 24) };
	}
}

void FastGrass::Setup() {
	static GamePatch hooks("FastGrass", {
		{ 0x5DAED2, { 0xE8, 0xB9, 0x18, 0x17, 0x00 }, CallTo(0x5DAED2, AfterMaterials) },
	});
	hooks.Set(MixSets::G_FastGrass);
	if (!MixSets::G_FastGrass)
		FreeAll();
}
