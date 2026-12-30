#pragma once

// Rigid transforms on RenderWare style matrices (right/up/at axes + pos).
// Templates, so RwMatrix and CMatrix can be mixed. `frame` has to be orthonormal.
namespace rigid {
	struct Vec { float x, y, z; };

	template <class A, class B>
	Vec Sub(const A& a, const B& b) {
		return { a.x - b.x, a.y - b.y, a.z - b.z };
	}

	template <class A, class B>
	float Dot(const A& a, const B& b) {
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	template <class V>
	void Store(V& out, const Vec& v) {
		out.x = v.x;
		out.y = v.y;
		out.z = v.z;
	}

	// World direction -> direction relative to `frame`
	template <class M, class V>
	Vec DirToLocal(const M& frame, const V& v) {
		return { Dot(v, frame.right), Dot(v, frame.up), Dot(v, frame.at) };
	}

	// Direction relative to `frame` -> world direction
	template <class M, class V>
	Vec DirToWorld(const M& frame, const V& v) {
		return {
			frame.right.x * v.x + frame.up.x * v.y + frame.at.x * v.z,
			frame.right.y * v.x + frame.up.y * v.y + frame.at.y * v.z,
			frame.right.z * v.x + frame.up.z * v.y + frame.at.z * v.z
		};
	}

	template <class M, class V>
	Vec PointToLocal(const M& frame, const V& p) {
		return DirToLocal(frame, Sub(p, frame.pos));
	}

	template <class M, class V>
	Vec PointToWorld(const M& frame, const V& p) {
		const Vec d = DirToWorld(frame, p);
		return { d.x + frame.pos.x, d.y + frame.pos.y, d.z + frame.pos.z };
	}

	// `world` expressed relative to `frame`
	template <class Out, class In, class M>
	void PoseToLocal(Out& out, const In& world, const M& frame) {
		Store(out.right, DirToLocal(frame, world.right));
		Store(out.up, DirToLocal(frame, world.up));
		Store(out.at, DirToLocal(frame, world.at));
		Store(out.pos, PointToLocal(frame, world.pos));
	}

	// Inverse of PoseToLocal
	template <class Out, class In, class M>
	void PoseToWorld(Out& out, const In& local, const M& frame) {
		Store(out.right, DirToWorld(frame, local.right));
		Store(out.up, DirToWorld(frame, local.up));
		Store(out.at, DirToWorld(frame, local.at));
		Store(out.pos, PointToWorld(frame, local.pos));
	}
}
