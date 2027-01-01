#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

/*
	The maths of FastGrass: where the tufts of a triangle grow, which of them are drawn together, and how the wind bends
	them. Doesn't use anything from the game, like ProcObjPlacement.h.

	The game moves every vertex of a tuft sideways in the wind: bending * height in the model. The bending is random for each
	tuft, but many tufts which are drawn together have only one matrix. It can move a vertex depending on where it is, so
	WindFit looks for the matrix that comes closest. What is left is known, and too close to the camera it isn't used.
*/
namespace GrassBatch {
	struct Point {
		float x, y, z;
	};

	inline float Distance(const Point& a, const Point& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

	struct Tuft {
		Point position;
		float width, height; // Scale of the model
		float bending;       // Times the wind
	};

	// Values of plants.dat
	struct Variation {
		float width, widthVariation;
		float height, heightVariation;
		float bendingVariation;
	};

	// CGrassRenderer::GenPointInTriangle
	inline Point PointInTriangle(const Point& a, const Point& b, const Point& c, float u, float v) {
		if (u + v > 1.0f) {
			u = 1.0f - u;
			v = 1.0f - v;
		}
		const float w = 1.0f - u - v;
		return { w * a.x + u * b.x + v * c.x, w * a.y + u * b.y + v * c.y, w * a.z + u * b.z + v * c.z };
	}

	// Random returns 0-1. The order of the calls is the one of the game, otherwise the tufts are somewhere else
	template<class Random>
	Tuft MakeTuft(const Point& a, const Point& b, const Point& c, const Variation& variation, Random&& random) {
		const float u = random(), v = random();
		Tuft tuft;
		tuft.position = PointInTriangle(a, b, c, u, v);
		tuft.width = random() * variation.widthVariation + variation.width;
		tuft.height = random() * variation.heightVariation + variation.height;
		tuft.bending = random() * variation.bendingVariation + 1.0f;
		return tuft;
	}

	// Splits them in halves until no group has more than maxCount, so that the ones next to each other are together.
	// The tufts of a group keep their order, they are transparent
	class Splitter {
	public:
		// Calls onGroup(first, count)
		template<class Function>
		void Split(std::vector<Tuft>& tufts, size_t maxCount, Function&& onGroup) {
			entries.clear();
			for (const Tuft& tuft : tufts)
				entries.push_back({ tuft, entries.size() });
			SplitRange(tufts, 0, entries.size(), (std::max<size_t>)(maxCount, 1), onGroup);
		}

	private:
		struct Entry {
			Tuft tuft;
			size_t order;
		};
		std::vector<Entry> entries; // Keeps its memory for the next triangle

		template<class Function>
		void SplitRange(std::vector<Tuft>& tufts, size_t first, size_t count, size_t maxCount, Function& onGroup) {
			const std::span<Entry> group(entries.data() + first, count);
			if (count <= maxCount) {
				std::ranges::sort(group, {}, &Entry::order);
				for (size_t i = 0; i < count; ++i)
					tufts[first + i] = group[i].tuft;
				if (count)
					onGroup(first, count);
				return;
			}
			const auto x = [](const Entry& entry) { return entry.tuft.position.x; };
			const auto y = [](const Entry& entry) { return entry.tuft.position.y; };
			const auto [left, right] = std::ranges::minmax_element(group, {}, x);
			const auto [back, front] = std::ranges::minmax_element(group, {}, y);
			const size_t half = count / 2;
			if (x(*right) - x(*left) > y(*front) - y(*back))
				std::ranges::nth_element(group, group.begin() + half, {}, x);
			else
				std::ranges::nth_element(group, group.begin() + half, {}, y);
			SplitRange(tufts, first, half, maxCount, onGroup);
			SplitRange(tufts, first + half, count - half, maxCount, onGroup);
		}
	};

	// How far the wind moves a point: base + x * perX + y * perY + z * perZ, in both directions and times the wind
	struct WindFit {
		float base = 0.0f, perX = 0.0f, perY = 0.0f, perZ = 0.0f;

		float At(const Point& p) const { return base + p.x * perX + p.y * perY + p.z * perZ; }

		// The one with the smallest squared difference to what the vertices should do
		static WindFit Find(std::span<const Point> points, std::span<const float> movements) {
			double m[4][5] = {};
			for (size_t i = 0; i < points.size(); ++i) {
				const double row[5] = { 1.0, points[i].x, points[i].y, points[i].z, movements[i] };
				for (int r = 0; r < 4; ++r)
					for (int c = 0; c < 5; ++c)
						m[r][c] += row[r] * row[c];
			}
			for (int i = 0; i < 4; ++i) // Against a division by zero if all points are on one plane
				m[i][i] += 1e-7 * m[i][i] + 1e-9;

			for (int i = 0; i < 4; ++i) { // Positive definite, so it doesn't need to look for a pivot
				for (int r = i + 1; r < 4; ++r) {
					const double factor = m[r][i] / m[i][i];
					for (int c = i; c < 5; ++c)
						m[r][c] -= factor * m[i][c];
				}
			}
			double x[4];
			for (int i = 3; i >= 0; --i) {
				x[i] = m[i][4];
				for (int c = i + 1; c < 4; ++c)
					x[i] -= m[i][c] * x[c];
				x[i] /= m[i][i];
			}
			return { float(x[0]), float(x[1]), float(x[2]), float(x[3]) };
		}

		// The largest difference, as a distance
		float Error(std::span<const Point> points, std::span<const float> movements) const {
			float largest = 0.0f;
			for (size_t i = 0; i < points.size(); ++i)
				largest = (std::max)(largest, std::fabs(At(points[i]) - movements[i]));
			return largest * 1.41421356f;
		}
	};

	// The triangles of a strip, in the order and with the front side that they have when it is drawn
	inline std::vector<uint16_t> StripToTriangles(std::span<const uint16_t> strip) {
		std::vector<uint16_t> triangles;
		for (size_t i = 0; i + 2 < strip.size(); ++i) {
			const uint16_t a = strip[i], b = strip[i + 1], c = strip[i + 2];
			if (a == b || b == c || a == c)
				continue;
			if (i % 2)
				triangles.insert(triangles.end(), { b, a, c });
			else
				triangles.insert(triangles.end(), { a, b, c });
		}
		return triangles;
	}

	// The vertices in the order in which the triangles use them. With these numbers, the triangles of a strip stay in their order when they are sorted
	inline std::vector<uint16_t> VertexOrder(std::span<const uint16_t> triangles) {
		std::vector<uint16_t> order;
		for (uint16_t vertex : triangles) {
			if (std::ranges::find(order, vertex) == order.end())
				order.push_back(vertex);
		}
		return order;
	}
}
