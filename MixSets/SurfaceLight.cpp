#include "SurfaceLight.h"
#include "SurfacePatch.h"
#include "plugin.h"
#include "CCamera.h"
#include "CEntity.h"
#include "CGame.h"
#include "CShadows.h"
#include "CTimer.h"
#include "CWorld.h"
#include "SurfaceInfos_c.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <span>
#include <vector>

extern SurfaceInfos_c& g_surfaceInfos; // Of plugin-sdk, but not in its header

using SurfacePatch::Point;
using SurfacePatch::Triangle;

namespace {
	constexpr size_t MAX_AREAS = 16;
	constexpr size_t MAX_TRIANGLES = 600;  // Of one area. Interiors have walls of many small triangles
	constexpr float AREA_MARGIN = 1.5f;    // So that a light can move a bit without looking for triangles again
	constexpr unsigned int AREA_TIME = 250; // Milliseconds. Doors move, objects break
	constexpr float MIN_WIDTH = 0.6f, MIN_HEIGHT = 1.5f; // Of boxes
	constexpr float MIN_TRIANGLES_WIDTH = 2.0f; // Of all collision triangles of a model together
	constexpr float STEEP = 0.5f;          // Triangles with a higher normal are ground
	constexpr float WALL_DISTANCE = 0.15f; // Of a light that was inside of a wall
	constexpr float SURFACE_OFFSET = 0.02f;

	// A part of the map, with its triangles
	struct Area {
		Point center;
		float radius = 0.0f; // 0 = not used yet
		unsigned int time;
		unsigned int lastUsed;
		std::vector<Triangle> triangles;
	};

	using RenderFunction = void(__cdecl*)();
	RenderFunction originalRender;

	SurfaceLight::Light nextLight;
	unsigned int lightFrame;
	Area areas[MAX_AREAS];
	unsigned int lastSearchFrame;

	Point ToPoint(const CVector& v) { return { v.x, v.y, v.z }; }

	// ---- Triangles of the map

	struct Transform {
		Point right, up, at, position;

		// Without GetMatrix, it would create one for every building
		explicit Transform(CEntity* entity) {
			if (const CMatrix* const matrix = entity->m_matrix) {
				right = ToPoint(matrix->right);
				up = ToPoint(matrix->up);
				at = ToPoint(matrix->at);
				position = ToPoint(matrix->pos);
			}
			else {
				const float heading = entity->m_placement.m_fHeading;
				right = { std::cos(heading), std::sin(heading), 0.0f };
				up = { -right.y, right.x, 0.0f };
				at = { 0.0f, 0.0f, 1.0f };
				position = ToPoint(entity->m_placement.m_vPosn);
			}
		}

		Point ToWorld(const Point& p) const { return right * p.x + up * p.y + at * p.z + position; }
		Point ToLocal(const Point& p) const {
			const Point offset = p - position;
			return { Dot(offset, right), Dot(offset, up), Dot(offset, at) };
		}
	};

	bool IsLit(unsigned char material) {
		return !g_surfaceInfos.IsSeeThrough(material) && !g_surfaceInfos.IsGlass(material);
	}

	void AddTriangle(Area& area, const Transform& transform, const Point& a, const Point& b, const Point& c) {
		Triangle triangle;
		if (area.triangles.size() < MAX_TRIANGLES && triangle.Set(transform.ToWorld(a), transform.ToWorld(b), transform.ToWorld(c))
			&& triangle.normal.z < STEEP && std::fabs(triangle.Distance(area.center)) < area.radius)
			area.triangles.push_back(triangle);
	}

	bool IsBoxInReach(const Point& center, float radius, const Point& min, const Point& max) {
		const Point closest = { std::clamp(center.x, min.x, max.x), std::clamp(center.y, min.y, max.y), std::clamp(center.z, min.z, max.z) };
		const Point offset = center - closest;
		return Dot(offset, offset) < radius * radius;
	}

	using Corners = std::array<Point, 3>;

	// The triangles of the drawn model which are close
	void FindDrawn(std::vector<Corners>& drawn, CEntity* entity, const Point& center, float radius) {
		drawn.clear();
		if (!entity->m_pRwObject || entity->m_pRwObject->type != rpATOMIC)
			return;
		const RpGeometry* const geometry = entity->m_pRwAtomic->geometry;
		const RwV3d* const vertices = geometry && geometry->numMorphTargets ? geometry->morphTarget->verts : nullptr;
		if (!vertices || !geometry->triangles)
			return;
		for (const RpTriangle& triangle : std::span(geometry->triangles, geometry->numTriangles)) {
			const RwV3d &a = vertices[triangle.vertIndex[0]], &b = vertices[triangle.vertIndex[1]], &c = vertices[triangle.vertIndex[2]];
			const Corners corners = { { { a.x, a.y, a.z }, { b.x, b.y, b.z }, { c.x, c.y, c.z } } };
			if (SurfacePatch::IsInReach(center, radius, corners[0], corners[1], corners[2]))
				drawn.push_back(corners);
		}
	}

	// Doors, and buildings with boxes instead of triangles. A third of all boxes isn't where something is drawn
	void AddBox(Area& area, const Transform& transform, const std::vector<Corners>& drawn, const Point& min, const Point& max) {
		const Point center = transform.ToLocal(area.center);
		for (const SurfacePatch::Axis axis : { &Point::x, &Point::y }) {
			const SurfacePatch::Axis sideways = axis == &Point::x ? &Point::y : &Point::x;
			if (max.*sideways - min.*sideways < MIN_WIDTH)
				continue;
			Point sides[2][4];
			SurfacePatch::GetSides(min, max, axis, sides);
			for (const auto& side : sides) {
				if (std::fabs(side[0].*axis - center.*axis) > area.radius)
					continue;
				SurfacePatch::DrawnSide drawnSide(side, axis, center, area.radius - AREA_MARGIN);
				for (const Corners& corners : drawn)
					drawnSide.Add(corners[0], corners[1], corners[2]);
				if (!drawnSide.IsDrawn())
					continue;
				AddTriangle(area, transform, side[0], side[1], side[2]);
				AddTriangle(area, transform, side[0], side[2], side[3]);
			}
		}
	}

	void AddEntity(Area& area, CEntity* entity) {
		if (!entity->bUsesCollision || !entity->bIsVisible || entity->m_nAreaCode != CGame::currArea && entity->m_nAreaCode != 13)
			return;
		const CColModel* const model = entity->GetColModel();
		const CCollisionData* const data = model ? model->m_pColData : nullptr;
		if (!data)
			return;

		const Transform transform(entity);
		const Point center = transform.ToLocal(area.center);
		if (!IsBoxInReach(center, area.radius, ToPoint(model->m_boundBox.m_vecMin), ToPoint(model->m_boundBox.m_vecMax)))
			return;

		static std::vector<Corners> drawn;
		bool isDrawnKnown = false;
		for (const CColBox& box : std::span(data->m_pBoxes, data->m_nNumBoxes)) {
			const Point min = ToPoint(box.m_vecMin), max = ToPoint(box.m_vecMax);
			if (max.z - min.z < MIN_HEIGHT || (std::max)(max.x - min.x, max.y - min.y) < MIN_WIDTH || !IsBoxInReach(center, area.radius, min, max) || !IsLit(box.m_nMaterial))
				continue;
			if (!isDrawnKnown)
				FindDrawn(drawn, entity, center, area.radius);
			isDrawnKnown = true;
			AddBox(area, transform, drawn, min, max);
		}

		const size_t numBefore = area.triangles.size();
		float minX = FLT_MAX, maxX = -FLT_MAX, minY = FLT_MAX, maxY = -FLT_MAX; // Of the triangles in reach
		for (int i = 0; i < data->m_nNumTriangles && area.triangles.size() < MAX_TRIANGLES; ++i) {
			const CColTriangle& triangle = data->m_pTriangles[i];
			Point v[3];
			const unsigned short indices[3] = { triangle.m_nVertA, triangle.m_nVertB, triangle.m_nVertC };
			for (int j = 0; j < 3; ++j) {
				const CompressedVector& vertex = data->m_pVertices[indices[j]];
				v[j] = { vertex.x / 128.0f, vertex.y / 128.0f, vertex.z / 128.0f };
			}
			if (!SurfacePatch::IsInReach(center, area.radius, v[0], v[1], v[2]) || !IsLit(triangle.m_nMaterial))
				continue;
			for (const Point& corner : v) {
				minX = (std::min)(minX, corner.x);
				maxX = (std::max)(maxX, corner.x);
				minY = (std::min)(minY, corner.y);
				maxY = (std::max)(maxY, corner.y);
			}
			AddTriangle(area, transform, v[0], v[1], v[2]);
		}
		// Trees and lamp posts are often much thinner than their collision
		if ((std::max)(maxX - minX, maxY - minY) < MIN_TRIANGLES_WIDTH)
			area.triangles.resize(numBefore);
	}

	template<class Node>
	void AddList(Area& area, void* first, bool onlyStatic) {
		for (Node* node = static_cast<Node*>(first); node; node = node->pNext) {
			CEntity* const entity = static_cast<CEntity*>(node->pItem);
			if (entity->m_nScanCode == CWorld::GetCurrentScanCode()) // In more than one sector
				continue;
			entity->m_nScanCode = CWorld::GetCurrentScanCode();
			if (!onlyStatic || entity->bIsStatic)
				AddEntity(area, entity);
		}
	}

	void Fill(Area& area) {
		area.triangles.clear();
		CWorld::AdvanceCurrentScanCode();
		const int lastX = std::clamp(CWorld::GetSectorIndexX(area.center.x + area.radius), 0, NUMSECTORS_X - 1);
		const int lastY = std::clamp(CWorld::GetSectorIndexY(area.center.y + area.radius), 0, NUMSECTORS_Y - 1);
		for (int y = std::clamp(CWorld::GetSectorIndexY(area.center.y - area.radius), 0, NUMSECTORS_Y - 1); y <= lastY; ++y) {
			for (int x = std::clamp(CWorld::GetSectorIndexX(area.center.x - area.radius), 0, NUMSECTORS_X - 1); x <= lastX; ++x) {
				AddList<CPtrNodeSingleLink>(area, CWorld::GetSector(x, y)->m_buildingList.GetNode(), false);
				AddList<CPtrNodeDoubleLink>(area, CWorld::GetRepeatSector(x % NUMREPEATSECTORS_X, y % NUMREPEATSECTORS_Y)->m_lists[REPEATSECTOR_OBJECTS].GetNode(), true);
			}
		}
	}

	// nullptr if it has to wait for the next frame
	const Area* GetArea(const Point& center, float radius) {
		const unsigned int now = CTimer::m_snTimeInMilliseconds;
		Area* oldest = &areas[0];
		for (Area& area : areas) {
			if (area.radius > 0.0f && now - area.time < AREA_TIME && Length(center - area.center) + radius <= area.radius) {
				area.lastUsed = now;
				return &area;
			}
			if (area.radius == 0.0f || (oldest->radius > 0.0f && now - area.lastUsed > now - oldest->lastUsed))
				oldest = &area;
		}

		// Many shooters at once must not do this in the same frame
		if (lastSearchFrame == CTimer::m_FrameCounter)
			return nullptr;
		lastSearchFrame = CTimer::m_FrameCounter;
		oldest->center = center;
		oldest->radius = radius + AREA_MARGIN;
		oldest->time = oldest->lastUsed = now;
		Fill(*oldest);
		return oldest;
	}

	// ---- Drawing

	class Buffer {
	public:
		// The triangles of the polygon meet at its center
		void Add(const SurfacePatch::Patch& patch, const SurfacePatch::Vertex& center, const Point& offset, const SurfaceLight::Light& light) {
			if (light.texture != texture || numVertices + std::size(patch.vertices) + 1 > std::size(vertices))
				Draw();
			texture = light.texture;
			const int first = numVertices;
			for (int i = 0; i < patch.count; ++i) {
				indices[numIndices++] = static_cast<RwImVertexIndex>(first);
				indices[numIndices++] = static_cast<RwImVertexIndex>(first + 1 + i);
				indices[numIndices++] = static_cast<RwImVertexIndex>(first + 1 + (i + 1) % patch.count);
			}
			AddVertex(center, patch.brightness, offset, light);
			for (int i = 0; i < patch.count; ++i)
				AddVertex(patch.vertices[i], patch.brightness, offset, light);
		}

		void Draw() {
			if (numVertices) {
				RwRenderStateSet(rwRENDERSTATETEXTURERASTER, RwTextureGetRaster(texture));
				if (RwIm3DTransform(vertices, numVertices, nullptr, rwIM3D_VERTEXUV)) {
					RwIm3DRenderIndexedPrimitive(rwPRIMTYPETRILIST, indices, numIndices);
					RwIm3DEnd();
				}
			}
			numVertices = numIndices = 0;
		}

	private:
		void AddVertex(const SurfacePatch::Vertex& source, float brightness, const Point& offset, const SurfaceLight::Light& light) {
			RwIm3DVertex& vertex = vertices[numVertices++];
			const Point position = source.position + offset;
			const float share = source.isHidden ? 0.0f : brightness;
			RwIm3DVertexSetPos(&vertex, position.x, position.y, position.z);
			RwIm3DVertexSetRGBA(&vertex, static_cast<RwUInt8>(light.red * share), static_cast<RwUInt8>(light.green * share), static_cast<RwUInt8>(light.blue * share), 255);
			RwIm3DVertexSetU(&vertex, source.u);
			RwIm3DVertexSetV(&vertex, source.v);
		}

		RwTexture* texture = nullptr;
		RwIm3DVertex vertices[512];
		RwImVertexIndex indices[512 * 3];
		int numVertices = 0, numIndices = 0;
	} buffer;

	// In front of the first wall on the way from the source
	Point GetPosition(const SurfaceLight::Light& light, const Area& area) {
		const Point source = ToPoint(light.source), way = ToPoint(light.position) - source;
		float share = 1.0f;
		for (const Triangle& triangle : area.triangles)
			share = (std::min)(share, SurfacePatch::FindHit(triangle, source, source + way));
		if (share < 1.0f)
			share = (std::max)(share - WALL_DISTANCE / Length(way), 0.0f);
		return source + way * share;
	}

	void Draw(const SurfaceLight::Light& light) {
		const Area* const area = GetArea(ToPoint(light.source), light.radius + CVector::Distance(light.source, light.position));
		if (!area)
			return;
		const Point position = GetPosition(light, *area);

		static SurfacePatch::LitList list;
		list.Find(area->triangles, position, light.radius);
		for (const auto& item : list) {
			if (item.isVisible)
				buffer.Add(item.patch, item.center, item.triangle->normal * SURFACE_OFFSET, light);
		}
	}

	void SetState(RwRenderState state, int value) {
		RwRenderStateSet(state, reinterpret_cast<void*>(value));
	}

	void DrawNextLight() {
		SetState(rwRENDERSTATEZWRITEENABLE, FALSE);
		SetState(rwRENDERSTATEZTESTENABLE, TRUE);
		SetState(rwRENDERSTATEVERTEXALPHAENABLE, TRUE);
		SetState(rwRENDERSTATEFOGENABLE, FALSE);
		SetState(rwRENDERSTATETEXTUREADDRESS, rwTEXTUREADDRESSCLAMP);
		SetState(rwRENDERSTATETEXTUREFILTER, rwFILTERLINEAR);
		SetState(rwRENDERSTATECULLMODE, rwCULLMODECULLNONE);
		SetState(rwRENDERSTATESRCBLEND, rwBLENDONE);
		SetState(rwRENDERSTATEDESTBLEND, rwBLENDONE);

		Draw(nextLight);
		buffer.Draw();

		// The same as after the shadows
		SetState(rwRENDERSTATESRCBLEND, rwBLENDSRCALPHA);
		SetState(rwRENDERSTATEDESTBLEND, rwBLENDINVSRCALPHA);
		SetState(rwRENDERSTATEVERTEXALPHAENABLE, FALSE);
		SetState(rwRENDERSTATEZWRITEENABLE, TRUE);
		SetState(rwRENDERSTATETEXTUREADDRESS, rwTEXTUREADDRESSWRAP);
		SetState(rwRENDERSTATECULLMODE, rwCULLMODECULLBACK);
	}

	void __cdecl RenderShadows() {
		originalRender();
		if (lightFrame == CTimer::m_FrameCounter)
			DrawNextLight();
	}
}

bool SurfaceLight::Setup() {
	constexpr uintptr_t CALL = 0x53E0C8;
	if (!originalRender && injector::ReadMemory<uint8_t>(CALL, true) == 0xE8)
		originalRender = reinterpret_cast<RenderFunction>(injector::MakeCALL(CALL, RenderShadows, true).as_int());
	return originalRender != nullptr;
}

void SurfaceLight::Add(const Light& light) {
	const auto getDistance = [](const Light& l) { return (l.position - TheCamera.GetPosition()).MagnitudeSqr(); };
	if (lightFrame == CTimer::m_FrameCounter && getDistance(light) >= getDistance(nextLight))
		return;
	constexpr float MAX_RADIUS = 10.0f; // The time for the search grows with it
	nextLight = light;
	nextLight.radius = (std::min)(light.radius, MAX_RADIUS);
	lightFrame = CTimer::m_FrameCounter;
}
