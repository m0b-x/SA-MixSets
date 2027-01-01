// MixSets/GrassBatch.h
#include "../../MixSets/GrassBatch.h"
#include "Check.h"
#include <array>
#include <random>
#include <tuple>

using namespace GrassBatch;

namespace {
	struct Corners {
		Point a, b, c;
	};
	const Corners FLAT = { { 0, 0, 10 }, { 20, 0, 10 }, { 0, 20, 10 } };
	const Corners SLOPE = { { 0, 0, 10 }, { 20, 0, 16 }, { 0, 20, 8 } };
	const Variation DRY = { 1.5f, 1.5f, 0.6f, 0.85f, 1.0f };

	std::vector<Tuft> MakeTufts(const Corners& t, const Variation& variation, int count) {
		std::mt19937 engine(5);
		std::uniform_real_distribution<float> random(0.0f, 1.0f);
		std::vector<Tuft> tufts;
		for (int i = 0; i < count; ++i)
			tufts.push_back(MakeTuft(t.a, t.b, t.c, variation, [&] { return random(engine); }));
		return tufts;
	}

	struct Vertices {
		std::vector<Point> points;
		std::vector<float> movements;
	};

	// Of a model with a bottom and a top
	Vertices MakeVertices(std::span<const Tuft> tufts) {
		Vertices result;
		for (const Tuft& tuft : tufts) {
			for (const Point p : { Point{ -1, 0, 0 }, Point{ 1, 0, 0 }, Point{ 0, 1, 0 }, Point{ -1, 0, 1 }, Point{ 1, 0, 1 }, Point{ 0, 1, 1 } }) {
				result.points.push_back({ tuft.position.x + p.x * tuft.width, tuft.position.y + p.y * tuft.width, tuft.position.z + p.z * tuft.height });
				result.movements.push_back(p.z * tuft.bending);
			}
		}
		return result;
	}

	void TestPointInTriangle() {
		const auto& [a, b, c] = SLOPE;
		auto same = [](const Point& p, const Point& q) { return Distance(p, q) < 0.0001f; };
		Check(same(PointInTriangle(a, b, c, 0, 0), a), "first corner");
		Check(same(PointInTriangle(a, b, c, 1, 0), b), "second corner");
		Check(same(PointInTriangle(a, b, c, 0, 1), c), "third corner");
		Check(same(PointInTriangle(a, b, c, 0.75f, 0.75f), PointInTriangle(a, b, c, 0.25f, 0.25f)), "outside is mirrored");
	}

	void TestOrderOfRandomNumbers() {
		const float numbers[] = { 0.25f, 0.5f, 0.1f, 0.2f, 0.3f };
		int next = 0;
		const Tuft tuft = MakeTuft(FLAT.a, FLAT.b, FLAT.c, { 1, 10, 2, 10, 10 }, [&] { return numbers[next++]; });
		Check(next == 5, "uses %d numbers", next);
		Check(std::fabs(tuft.position.x - 5) < 0.001f && std::fabs(tuft.position.y - 10) < 0.001f, "position %g %g", tuft.position.x, tuft.position.y);
		Check(std::fabs(tuft.width - 2) < 0.001f && std::fabs(tuft.height - 4) < 0.001f && std::fabs(tuft.bending - 4) < 0.001f, "sizes");
	}

	void TestSplit() {
		Splitter splitter;
		for (int count : { 0, 1, 8, 32, 33, 100, 1000 }) {
			const std::vector<Tuft> before = MakeTufts(SLOPE, DRY, count);
			std::vector<Tuft> after = before;
			size_t next = 0;
			splitter.Split(after, 32, [&](size_t first, size_t size) {
				Check(first == next && size > 0 && size <= 32, "%d tufts: group %zu + %zu", count, first, size);
				next = first + size;
				auto orderOf = [&](const Tuft& tuft) { return std::ranges::find(before, tuft.position.x, [](const Tuft& t) { return t.position.x; }) - before.begin(); };
				for (size_t i = first + 1; i < first + size; ++i)
					Check(orderOf(after[i - 1]) < orderOf(after[i]), "%d tufts: order in a group", count);
			});
			Check(next == before.size(), "%d tufts: %zu are in groups", count, next);
		}
	}

	// Otherwise the wind doesn't fit as well, and more tufts are drawn outside of the view
	void TestSizeOfGroups() {
		const Corners LONG_X = { { 0, 0, 0 }, { 100, 0, 0 }, { 0, 4, 0 } }, LONG_Y = { { 0, 0, 0 }, { 4, 0, 0 }, { 0, 100, 0 } };
		for (const auto& [corners, count, largest] : { std::tuple(FLAT, 1000, 7.0f), std::tuple(LONG_X, 256, 50.0f), std::tuple(LONG_Y, 256, 50.0f) }) {
			std::vector<Tuft> tufts = MakeTufts(corners, DRY, count);
			Splitter().Split(tufts, 32, [&](size_t first, size_t size) {
				Point low = tufts[first].position, high = low;
				for (const Tuft& tuft : std::span(tufts).subspan(first, size)) {
					low = { (std::min)(low.x, tuft.position.x), (std::min)(low.y, tuft.position.y), 0 };
					high = { (std::max)(high.x, tuft.position.x), (std::max)(high.y, tuft.position.y), 0 };
				}
				Check((std::max)(high.x - low.x, high.y - low.y) < largest, "%d tufts: group of %zu is %g x %g units large", count, size, high.x - low.x, high.y - low.y);
			});
		}
	}

	void TestWindOfEqualTufts() {
		const std::vector<Tuft> tufts = MakeTufts(FLAT, { 1, 1, 0.7f, 0, 0 }, 16);
		const Vertices v = MakeVertices(tufts);
		const WindFit fit = WindFit::Find(v.points, v.movements);
		Check(fit.Error(v.points, v.movements) < 0.001f, "flat ground without variation is exact, but it is %g", fit.Error(v.points, v.movements));
		Check(std::fabs(fit.perZ - 1 / 0.7f) < 0.001f, "perZ %g", fit.perZ);
	}

	void TestWindOfDifferentTufts() {
		for (const Corners& corners : { FLAT, SLOPE }) {
			const std::vector<Tuft> tufts = MakeTufts(corners, DRY, 32);
			const Vertices v = MakeVertices(tufts);
			const WindFit fit = WindFit::Find(v.points, v.movements);
			auto squares = [&](const WindFit& other) {
				double sum = 0;
				for (size_t i = 0; i < v.points.size(); ++i)
					sum += std::pow(other.At(v.points[i]) - v.movements[i], 2);
				return sum;
			};
			const double best = squares(fit);
			for (float change : { -0.001f, 0.001f }) {
				Check(squares({ fit.base + change, fit.perX, fit.perY, fit.perZ }) > best, "base isn't the best");
				Check(squares({ fit.base, fit.perX + change, fit.perY, fit.perZ }) > best, "perX isn't the best");
				Check(squares({ fit.base, fit.perX, fit.perY + change, fit.perZ }) > best, "perY isn't the best");
				Check(squares({ fit.base, fit.perX, fit.perY, fit.perZ + change }) > best, "perZ isn't the best");
			}
			Check(fit.Error(v.points, v.movements) < WindFit().Error(v.points, v.movements), "error %g", fit.Error(v.points, v.movements));
		}
	}

	// Where the game moves the vertices, and where the matrix does it
	void TestError() {
		const Vertices v = MakeVertices(MakeTufts(SLOPE, DRY, 32));
		const WindFit fit = WindFit::Find(v.points, v.movements);
		float largest = 0.0f;
		for (size_t i = 0; i < v.points.size(); ++i) {
			const Point& p = v.points[i];
			const float x = fit.base + p.x * fit.perX + p.y * fit.perY + p.z * fit.perZ;
			largest = (std::max)(largest, Distance({ p.x + v.movements[i], p.y + v.movements[i], p.z }, { p.x + x, p.y + x, p.z }));
		}
		Check(std::fabs(fit.Error(v.points, v.movements) - largest) < 0.001f, "error %g instead of %g", fit.Error(v.points, v.movements), largest);

		const std::vector<Point> points = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 } };
		const std::vector<float> movements = { 1, -3, 2 };
		Check(std::fabs(WindFit().Error(points, movements) - std::hypot(3.0f, 3.0f)) < 0.001f, "error of no wind %g", WindFit().Error(points, movements));
	}

	void TestPointsOnPlane() {
		const std::vector<Point> points = { { 0, 0, 5 }, { 1, 0, 5 }, { 0, 1, 5 }, { 1, 1, 5 } };
		const std::vector<float> movements = { 1, 1, 1, 1 };
		const WindFit fit = WindFit::Find(points, movements);
		Check(fit.Error(points, movements) < 0.01f, "error %g", fit.Error(points, movements));
	}

	void TestStrip() {
		const std::vector<uint16_t> strip = { 0, 1, 2, 3, 3, 4, 5, 6 };
		const std::vector<uint16_t> expected = { 0, 1, 2, 2, 1, 3, 3, 4, 5, 5, 4, 6 }; // 2 3 3 and 3 3 4 have no surface
		Check(StripToTriangles(strip) == expected, "triangles of a strip");
		Check(StripToTriangles(std::vector<uint16_t>{ 1, 2 }).empty(), "a strip with two points");
	}

	// Like RenderWare sorts them: by the lowest number, then by the next ones
	void TestVertexOrder() {
		const std::vector<uint16_t> triangles = StripToTriangles(std::vector<uint16_t>{ 7, 2, 9, 4, 4, 0, 5, 3, 1 });
		const std::vector<uint16_t> order = VertexOrder(triangles);
		Check(order.size() == 9 - 1, "%zu vertices", order.size());
		std::vector<std::array<ptrdiff_t, 3>> numbers;
		for (size_t i = 0; i < triangles.size(); i += 3) {
			std::array<ptrdiff_t, 3> triangle;
			for (int corner = 0; corner < 3; ++corner)
				triangle[corner] = std::ranges::find(order, triangles[i + corner]) - order.begin();
			std::ranges::sort(triangle);
			numbers.push_back(triangle);
		}
		Check(std::ranges::is_sorted(numbers), "sorted triangles are in the order of the strip");
	}
}

int main() {
	TestPointInTriangle();
	TestOrderOfRandomNumbers();
	TestSplit();
	TestSizeOfGroups();
	TestWindOfEqualTufts();
	TestWindOfDifferentTufts();
	TestError();
	TestPointsOnPlane();
	TestStrip();
	TestVertexOrder();
	return Summary("GrassBatch");
}
