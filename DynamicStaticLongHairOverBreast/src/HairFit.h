#pragma once
// Engine-independent hair refit. All points are in body bind space (Z up, Y forward, standard
// skeleton: head bone at Z 120.34). Static hair in front of the chest is moved along Y only:
// it is laid on the front surface of body + outfit, then hangs down from there.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace HairFit
{
	struct V3
	{
		float x, y, z;
	};

	struct Params
	{
		float margin = 0.35f;     // gap between surface and the innermost hair
		float thick = 0.45f;      // how much of the original hair thickness to keep
		float maxThick = 2.6f;    // upper limit of the whole hair layer
		float fall = 0.3f;        // how fast hair may move back towards the body below the chest
		float sag = 0.6f;         // between head and chest: 0 = taut line, 1 = lies on the upper chest
		float hug = 0.8f;         // how much hair sticking out beside the chest is pulled in
		float smooth = 2.5f;      // width of outfit folds and details the hair glides over
		float snug = 1.f;         // final press along the real 3D distance, 0 = off
		float zTop = 113.f;       // hair is attached here and untouched above
		float armX = 13.5f;       // triangles further out are arms, ignored
	};

	// A closer fit (a_amount 0-1): nothing bridges the hollow above the chest, the hair follows the
	// body or outfit below it and the layer is flatter.
	inline Params Closer(Params a_p, float a_amount)
	{
		a_p.sag += (1.f - a_p.sag) * a_amount;
		a_p.fall += (std::max(a_p.fall, 1.1f) - a_p.fall) * a_amount;
		a_p.thick *= 1 - 0.3f * a_amount;
		a_p.maxThick *= 1 - 0.4f * a_amount;
		return a_p;
	}

	struct Stats
	{
		int   front = 0;      // hair vertices in front of the chest/belly
		int   below = 0;      // of these, under the surface
		int   floating = 0;   // of these, more than 3 units away
		float deepest = 0.f;
	};

	class Grid
	{
	public:
		static constexpr int   NX = 81, NZ = 133;
		static constexpr float X0 = -20.f, Z0 = 50.f, X1 = 20.f, Z1 = 116.f, Inv = 2.f;

		explicit Grid(float a_fill = 0.f) : d(NX * NZ, a_fill) {}
		float&       at(int i, int k) { return d[i * NZ + k]; }
		const float& at(int i, int k) const { return d[i * NZ + k]; }

		static bool Cell(float x, float z, int& i, int& k)
		{
			if (!(std::fabs(x) < X1) || !(z > Z0) || !(z < Z1))
				return false;
			i = static_cast<int>(std::nearbyint((x - X0) * Inv));
			k = static_cast<int>(std::nearbyint((z - Z0) * Inv));
			return true;
		}

		float Sample(float x, float z) const
		{
			const float fx = (std::clamp(x, X0, X1) - X0) * Inv, fz = (std::clamp(z, Z0, Z1) - Z0) * Inv;
			const int   i = std::min(static_cast<int>(fx), NX - 2), k = std::min(static_cast<int>(fz), NZ - 2);
			const float u = fx - i, v = fz - k;
			return (at(i, k) * (1 - u) + at(i + 1, k) * u) * (1 - v) + (at(i, k + 1) * (1 - u) + at(i + 1, k + 1) * u) * v;
		}

		Grid MaxFilter(int a_rx, int a_rz) const
		{
			Grid t, r;
			for (int i = 0; i < NX; ++i)
				for (int k = 0; k < NZ; ++k) {
					float m = -1e9f;
					for (int b = -a_rz; b <= a_rz; ++b)
						m = std::max(m, at(i, Mirror(k + b, NZ)));
					t.at(i, k) = m;
				}
			for (int i = 0; i < NX; ++i)
				for (int k = 0; k < NZ; ++k) {
					float m = -1e9f;
					for (int a = -a_rx; a <= a_rx; ++a)
						m = std::max(m, t.at(Mirror(i + a, NX), k));
					r.at(i, k) = m;
				}
			return r;
		}

		Grid MinFilter(int a_rx, int a_rz) const
		{
			Grid n = *this;
			for (auto& v : n.d)
				v = -v;
			n = n.MaxFilter(a_rx, a_rz);
			for (auto& v : n.d)
				v = -v;
			return n;
		}

		Grid Gauss(float a_sx, float a_sz) const
		{
			const auto wx = Kernel(a_sx), wz = Kernel(a_sz);
			const int  rx = static_cast<int>(wx.size()) - 1, rz = static_cast<int>(wz.size()) - 1;
			Grid       t, r;
			for (int i = 0; i < NX; ++i)
				for (int k = 0; k < NZ; ++k) {
					double s = 0;
					for (int a = -rx; a <= rx; ++a)
						s += wx[std::abs(a)] * at(Mirror(i + a, NX), k);
					t.at(i, k) = static_cast<float>(s);
				}
			for (int i = 0; i < NX; ++i)
				for (int k = 0; k < NZ; ++k) {
					double s = 0;
					for (int b = -rz; b <= rz; ++b)
						s += wz[std::abs(b)] * t.at(i, Mirror(k + b, NZ));
					r.at(i, k) = static_cast<float>(s);
				}
			return r;
		}

		std::vector<float> d;

	private:
		static int Mirror(int i, int n)
		{
			while (i < 0 || i >= n)
				i = i < 0 ? -i - 1 : 2 * n - 1 - i;
			return i;
		}
		static std::vector<double> Kernel(float s)
		{
			const int           r = static_cast<int>(4.0 * s + 0.5);
			std::vector<double> w(r + 1);
			double              sum = 0;
			for (int i = 0; i <= r; ++i) {
				w[i] = std::exp(-0.5 * i * i / (static_cast<double>(s) * s));
				sum += i ? 2 * w[i] : w[i];
			}
			for (auto& v : w)
				v /= sum;
			return w;
		}
	};

	inline float SmoothStep(float a, float b, float v)
	{
		const float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
		return t * t * (3 - 2 * t);
	}

	// Front-most Y of body + outfit per (x, z) cell. Empty cells stay at -99.
	class Surface
	{
	public:
		Surface() : g(-99.f), skin(0.f) {}

		void AddTriangle(const V3& a, const V3& b, const V3& c, float a_armX, bool a_skin = false)
		{
			// Shoulders count (hair lies on them), the arms below do not: they move.
			const float limit = std::min({ a.z, b.z, c.z }) > 97.f ? 19.f : a_armX;
			if (std::fabs(a.x) >= limit || std::fabs(b.x) >= limit || std::fabs(c.x) >= limit)
				return;
			if (std::max({ a.z, b.z, c.z }) <= Grid::Z0 || std::min({ a.z, b.z, c.z }) >= Grid::Z1)
				return;
			if (a.y < -6.f && b.y < -6.f && c.y < -6.f)
				return;  // the back; the surface never goes behind -6
			auto len = [](const V3& p, const V3& q) { return std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z)); };
			const int n = std::clamp(static_cast<int>(std::ceil(std::max({ len(a, b), len(a, c), len(b, c) }) / 0.45f)), 1, 40);
			for (int i = 0; i <= n; ++i)
				for (int j = 0; i + j <= n; ++j) {
					const float u = static_cast<float>(i) / n, v = static_cast<float>(j) / n, w = 1 - u - v;
					int         cx, cz;
					if (Grid::Cell(a.x * w + b.x * u + c.x * v, a.z * w + b.z * u + c.z * v, cx, cz)) {
						const float y = a.y * w + b.y * u + c.y * v;
						points.push_back({ a.x * w + b.x * u + c.x * v, y, a.z * w + b.z * u + c.z * v });
						if (auto& cell = g.at(cx, cz); y > cell) {
							cell = y;
							skin.at(cx, cz) = a_skin ? 1.f : 0.f;
						}
					}
				}
			++triangles;
		}

		bool Valid() const
		{
			// most of the chest area must be covered, otherwise there is no usable body
			int hit = 0, all = 0;
			for (int i = 24; i <= 56; ++i)
				for (int k = 60; k <= 106; ++k, ++all)
					hit += g.at(i, k) > -50.f;
			return hit * 2 > all;
		}

		// How much of the chest shows bare skin: 0 = dressed, 1 = nothing on.
		float Bareness() const
		{
			float bare = 0;
			int   all = 0;
			for (int i = 22; i <= 58; ++i)
				for (int k = 68; k <= 110; ++k)
					if (g.at(i, k) > -50.f) {
						bare += skin.at(i, k);
						++all;
					}
			return all ? SmoothStep(0.35f, 0.8f, bare / all) : 0.f;
		}

		// The surface hair lies on. a_inner = innermost hair layer, gives the attachment at the head.
		Grid Drape(const Params& a_p, const Grid& a_inner) const
		{
			Grid      r = g;
			const int mid = Grid::NX / 2;
			for (int dir : { 1, -1 })
				for (int i = mid + dir; i >= 0 && i < Grid::NX; i += dir)
					for (int k = 0; k < Grid::NZ; ++k)
						if (r.at(i, k) < -50.f)
							r.at(i, k) = r.at(i - dir, k) - 0.8f;
			for (auto& v : r.d)
				v = std::max(v, -6.f);

			// Glide over folds, straps and the gap between the breasts: close, smooth, then lift the
			// result as a whole where it cuts into the real surface.
			const int  c = std::max(1, static_cast<int>(std::lround(a_p.smooth * Grid::Inv)));
			const Grid s = Lift(r.MaxFilter(c, c).MinFilter(c, c).Gauss(a_p.smooth, a_p.smooth), r);

			const int kTop = static_cast<int>((a_p.zTop - Grid::Z0) * Grid::Inv);
			const int kLow = static_cast<int>((78.f - Grid::Z0) * Grid::Inv), kHigh = static_cast<int>((107.f - Grid::Z0) * Grid::Inv);
			Grid      y = s;
			for (int i = 0; i < Grid::NX; ++i) {
				int apex = kLow;
				for (int k = kLow; k <= kHigh; ++k)
					if (s.at(i, k) >= s.at(i, apex))
						apex = k;
				// Taut string from the head over whatever sticks out, then let it sag.
				const float top = std::max(a_inner.at(i, kTop), s.at(i, kTop));
				for (int k = kTop; k < Grid::NZ; ++k)
					y.at(i, k) = top;
				int   at = kTop;
				float from = top;
				while (at > apex) {
					int   next = apex;
					float best = 1e9f;
					for (int k = at - 1; k >= apex; --k) {
						const float slope = (from - s.at(i, k)) / static_cast<float>(at - k);
						if (slope <= best) {
							best = slope;
							next = k;
						}
					}
					for (int k = at - 1; k >= next; --k)
						y.at(i, k) = from - best * static_cast<float>(at - k);
					at = next;
					from = s.at(i, next);
				}
				for (int k = apex; k < kTop; ++k) {
					const float t = static_cast<float>(kTop - k) / static_cast<float>(kTop - apex);  // 0 at the head
					const float sag = a_p.sag * SmoothStep(0.f, 0.5f, t);
					y.at(i, k) += (std::min(s.at(i, k), y.at(i, k)) - y.at(i, k)) * sag;
				}
				for (int k = apex - 1; k >= 0; --k)
					y.at(i, k) = std::max(s.at(i, k), y.at(i, k + 1) - a_p.fall * 0.5f);
			}
			return Lift(y.Gauss(1.5f, 1.5f), r, kTop - 6);
		}

		// Half width of the torso per height, for pulling in hair at the sides.
		std::vector<float> HalfWidth() const
		{
			std::vector<float> raw(Grid::NZ, 9.f), out(Grid::NZ);
			for (int k = 0; k < Grid::NZ; ++k)
				for (int i = 0; i < Grid::NX; ++i)
					if (g.at(i, k) > -1.f)
						raw[k] = std::clamp(std::fabs(Grid::X0 + i / Grid::Inv), raw[k], 12.5f);
			for (int k = 0; k < Grid::NZ; ++k) {
				float sum = 0;
				int   n = 0;
				for (int b = std::max(0, k - 8); b <= std::min(Grid::NZ - 1, k + 8); ++b, ++n)
					sum += raw[b];
				out[k] = sum / n;
			}
			return out;
		}

		Stats Measure(const std::vector<V3>& a_hair) const
		{
			Stats st;
			for (const auto& p : a_hair) {
				int i, k;
				if (std::fabs(p.x) >= 15.f || p.z <= 62.f || p.z >= 106.f || p.y <= -1.f || !Grid::Cell(p.x, p.z, i, k) || g.at(i, k) < -50.f)
					continue;
				const float s = p.y - g.at(i, k);
				++st.front;
				st.below += s < 0;
				st.floating += s > 3.f;
				st.deepest = std::min(st.deepest, s);
			}
			return st;
		}

		// Raise a smooth surface, smoothly, until it clears the detailed one.
		static Grid Lift(Grid a_smooth, const Grid& a_detail, int a_kMax = Grid::NZ)
		{
			Grid need;
			for (int i = 0; i < Grid::NX; ++i)
				for (int k = 0; k < a_kMax; ++k)
					need.at(i, k) = std::max(a_detail.at(i, k) - a_smooth.at(i, k), 0.f);
			need = need.MaxFilter(3, 3).Gauss(1.5f, 1.5f);
			for (std::size_t n = 0; n < need.d.size(); ++n)
				a_smooth.d[n] += need.d[n];
			return a_smooth;
		}

		std::vector<V3> points;  // samples of everything added, for Near

		Grid g, skin;  // skin: 1 where the front-most mesh is bare skin
		int  triangles = 0;
	};

	// Nearest surface sample around the torso.
	class Near
	{
	public:
		explicit Near(const std::vector<V3>& a_points)
		{
			// one sample per half unit is enough
			std::vector<bool> used(static_cast<std::size_t>(8) * NX * NY * NZ);
			for (const auto& p : a_points) {
				int i, j, k;
				if (!Cell(p, 2.f, i, j, k))
					continue;
				if (const std::size_t n = (static_cast<std::size_t>(i) * 2 * NY + j) * 2 * NZ + k; !used[n]) {
					used[n] = true;
					points.push_back(p);
				}
			}
			cell.assign(static_cast<std::size_t>(NX) * NY * NZ, -1);
			for (int n = 0; n < static_cast<int>(points.size()); ++n)
				if (int i, j, k; Cell(points[n], 1.f, i, j, k))
					Offer(i, j, k, n);
			// Spread to the empty cells, forwards and backwards.
			for (int pass = 0; pass < 2; ++pass) {
				for (int i = 0; i < NX; ++i)
					for (int j = 0; j < NY; ++j)
						for (int k = 0; k < NZ; ++k)
							Spread(i, j, k, -1);
				for (int i = NX - 1; i >= 0; --i)
					for (int j = NY - 1; j >= 0; --j)
						for (int k = NZ - 1; k >= 0; --k)
							Spread(i, j, k, 1);
			}
		}

		// False outside the covered space.
		bool Find(const V3& a_p, V3& a_point, float& a_distance) const
		{
			int i, j, k, best = -1;
			if (!Cell(a_p, 1.f, i, j, k))
				return false;
			float d = 1e9f;
			for (int a = std::max(i - 1, 0); a <= std::min(i + 1, NX - 1); ++a)
				for (int b = std::max(j - 1, 0); b <= std::min(j + 1, NY - 1); ++b)
					for (int c = std::max(k - 1, 0); c <= std::min(k + 1, NZ - 1); ++c)
						if (const int n = cell[Index(a, b, c)]; n >= 0)
							if (const float e = Square(a_p, points[n]); e < d) {
								d = e;
								best = n;
							}
			if (best < 0)
				return false;
			a_point = points[best];
			a_distance = std::sqrt(d);
			return true;
		}

	private:
		static constexpr int   NX = 44, NY = 36, NZ = 64;
		static constexpr float X0 = -22.f, Y0 = -10.f, Z0 = 52.f;

		static bool Cell(const V3& p, float a_scale, int& i, int& j, int& k)
		{
			const float x = (p.x - X0) * a_scale, y = (p.y - Y0) * a_scale, z = (p.z - Z0) * a_scale;
			if (!(x >= 0 && y >= 0 && z >= 0 && x < NX * a_scale && y < NY * a_scale && z < NZ * a_scale))
				return false;
			i = static_cast<int>(x);
			j = static_cast<int>(y);
			k = static_cast<int>(z);
			return true;
		}
		static std::size_t Index(int i, int j, int k) { return (static_cast<std::size_t>(i) * NY + j) * NZ + k; }
		static float       Square(const V3& a, const V3& b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z); }
		void               Offer(int i, int j, int k, int n)
		{
			auto&    c = cell[Index(i, j, k)];
			const V3 m{ X0 + i + 0.5f, Y0 + j + 0.5f, Z0 + k + 0.5f };
			if (c < 0 || Square(m, points[n]) < Square(m, points[c]))
				c = n;
		}
		void Spread(int i, int j, int k, int a_dir)
		{
			for (const auto& o : { std::array{ 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } }) {
				const int a = i + a_dir * o[0], b = j + a_dir * o[1], c = k + a_dir * o[2];
				if (a >= 0 && b >= 0 && c >= 0 && a < NX && b < NY && c < NZ)
					if (const int n = cell[Index(a, b, c)]; n >= 0)
						Offer(i, j, k, n);
			}
		}

		std::vector<V3>  points;
		std::vector<int> cell;
	};

	// Presses the refitted hair onto the body along the real distance, also beside the chest where
	// moving along Y does nothing. Neighbouring hair moves together (the pull is averaged in space),
	// so locks keep their shape and do not crease over outfit details.
	inline void Press(const std::vector<std::vector<V3>*>& a_shapes, const Surface& a_surface, const Params& a_p)
	{
		if (a_p.snug <= 0.f)
			return;
		constexpr float       kCell = 1.5f;
		constexpr int         MX = 30, MY = 26, MZ = 44;
		const Near            near_(a_surface.points);
		const float           base = a_p.margin + 0.1f, most = std::max(a_p.maxThick, 0.3f);
		std::vector<float>    target;
		std::vector<float>    field(static_cast<std::size_t>(MX) * MY * MZ * 4);
		auto                  weight = [&](const V3& p) { return (1 - SmoothStep(103.f, a_p.zTop - 1.f, p.z)) * SmoothStep(-3.f, 1.f, p.y) * (1 - SmoothStep(17.f, 20.f, std::fabs(p.x))); };
		auto                  corners = [&](const V3& p, auto&& f) {
            const float x = (p.x + 22.f) / kCell, y = (p.y + 10.f) / kCell, z = (p.z - 52.f) / kCell;
            const int   i = static_cast<int>(x), j = static_cast<int>(y), k = static_cast<int>(z);
            if (x < 0 || y < 0 || z < 0 || i >= MX - 1 || j >= MY - 1 || k >= MZ - 1)
                return;
            for (int c = 0; c < 8; ++c) {
                const int   a = c & 1, b = c >> 1 & 1, d = c >> 2;
                const float w = (a ? x - i : 1 - x + i) * (b ? y - j : 1 - y + j) * (d ? z - k : 1 - z + k);
                f(&field[((static_cast<std::size_t>(i + a) * MY + j + b) * MZ + k + d) * 4], w);
            }
		};
		for (int round = 0; round < 4; ++round) {
			std::fill(field.begin(), field.end(), 0.f);
			std::size_t n = 0;
			for (auto* shape : a_shapes)
				for (const auto& p : *shape) {
					const auto  at = n++;
					V3          s;
					float       d = 0;
					const bool  ok = weight(p) > 0.f && near_.Find(p, s, d);
					if (!round) {
						// Keep the order of the layers, but flatter.
						const float over = std::max(d - base, 0.f) * 0.5f;
						target.push_back(ok ? std::min(d, base + most * std::tanh(over / most)) : -1.f);
					}
					if (!ok || target[at] < 0.f)
						continue;
					const float pull = d > 1e-3f ? std::max(d - target[at], 0.f) / d : 0.f;
					corners(p, [&](float* c, float w) {
						c[0] += w * pull * (s.x - p.x);
						c[1] += w * pull * (s.y - p.y);
						c[2] += w * pull * (s.z - p.z);
						c[3] += w;
					});
				}
			// Average over neighbouring cells, [1 2 1] along each axis.
			for (const std::size_t step : { std::size_t(MY) * MZ * 4, std::size_t(MZ) * 4, std::size_t(4) }) {
				const auto old = field;
				for (std::size_t c = 0; c < field.size(); ++c)
					field[c] = 2 * old[c] + (c >= step ? old[c - step] : 0.f) + (c + step < old.size() ? old[c + step] : 0.f);
			}
			for (auto* shape : a_shapes)
				for (auto& p : *shape) {
					const float w = weight(p) * a_p.snug;
					V3          s;
					float       d;
					if (w <= 0.f || !near_.Find(p, s, d) || d < 1e-3f)
						continue;
					V3    m{ 0, 0, 0 };
					float sum = 0;
					corners(p, [&](float* c, float k) {
						m.x += k * c[0];
						m.y += k * c[1];
						m.z += k * c[2];
						sum += k * c[3];
					});
					if (sum < 1e-4f)
						continue;
					m = { m.x / sum * w, m.y / sum * w, m.z / sum * w };
					// never closer than the gap
					const float in = (m.x * (s.x - p.x) + m.y * (s.y - p.y) + m.z * (s.z - p.z)) / d, room = std::max(d - a_p.margin, 0.f);
					const float k = in > room ? room / in : 1.f;
					p = { p.x + m.x * k, p.y + m.y * k, p.z + m.z * k };
				}
		}
		for (auto* shape : a_shapes)
			for (auto& p : *shape)
				if (weight(p) > 0.5f && std::fabs(p.x) < 14.f && p.y > 0.f)
					if (int i, k; Grid::Cell(p.x, p.z, i, k))
						p.y = std::max(p.y, a_surface.g.at(i, k) + a_p.margin * 0.5f);
	}

	// Share of vertices hanging in front of the chest.
	inline float ChestShare(const std::vector<V3>& a_hair)
	{
		std::size_t n = 0;
		for (const auto& p : a_hair)
			n += p.y > 1.5f && std::fabs(p.x) < 14.f && p.z < 102.34f;
		return a_hair.empty() ? 0.f : static_cast<float>(n) / a_hair.size();
	}

	// Innermost (a_sign = -1) or outermost (+1) hair layer, shared by all hair shapes of one head.
	inline Grid HairLayer(const std::vector<const std::vector<V3>*>& a_shapes, float a_sign)
	{
		Grid l(-99.f);
		for (auto* shape : a_shapes)
			for (const auto& p : *shape) {
				int i, k;
				if (p.y > -1.f && p.z < 114.f && Grid::Cell(p.x, p.z, i, k))
					l.at(i, k) = std::max(l.at(i, k), a_sign * p.y);
			}
		l = l.MaxFilter(4, 6);
		Grid ok;
		for (std::size_t n = 0; n < l.d.size(); ++n) {
			const bool has = l.d[n] > -90.f;
			ok.d[n] = has ? 1.f : 0.f;
			l.d[n] = has ? a_sign * l.d[n] : 0.f;
		}
		l = l.Gauss(4.f, 7.f);
		ok = ok.Gauss(4.f, 7.f);
		for (std::size_t n = 0; n < l.d.size(); ++n)
			l.d[n] /= std::max(ok.d[n], 1e-6f);
		return l;
	}

	struct Layers
	{
		explicit Layers(const std::vector<const std::vector<V3>*>& a_shapes) : inner(HairLayer(a_shapes, -1.f)), outer(HairLayer(a_shapes, 1.f)) {}
		Grid inner, outer;
	};

	// Returns how many vertices moved noticeably.
	inline int Refit(std::vector<V3>& a_hair, const Surface& a_surface, const Grid& a_drape, const Layers& a_layers, const Params& a_p)
	{
		int        moved = 0;
		const auto width = a_surface.HalfWidth();
		for (auto& p : a_hair) {
			const float front = (1 - SmoothStep(a_p.zTop - 3.f, a_p.zTop + 1.f, p.z)) * SmoothStep(-3.f, 1.f, p.y);
			if (front <= 0.f)
				continue;
			const float inner = a_layers.inner.Sample(p.x, p.z), total = std::max(a_layers.outer.Sample(p.x, p.z) - inner, 0.5f);
			const float keep = std::min((p.y - inner) * std::min(a_p.thick, a_p.maxThick / total), a_p.maxThick * 1.5f);

			// Hair sticking out beside the chest: pull it in, more the further out it is.
			const float edge = width[std::clamp(static_cast<int>((p.z - Grid::Z0) * Grid::Inv), 0, Grid::NZ - 1)] - 2.f;
			if (const float over = std::fabs(p.x) - edge; over > 0.f) {
				const float pull = a_p.hug * over * over / (over + 2.f) * front * (1 - SmoothStep(97.f, 106.f, p.z));
				p.x -= std::copysign(pull, p.x);
			}
			const float w = front * (1 - SmoothStep(14.f, 18.f, std::fabs(p.x)));
			float       move = a_drape.Sample(p.x, p.z) + a_p.margin + keep - p.y;
			// Beside the torso, below the shoulders, nothing carries the hair: push it out of the body,
			// but do not pull it back.
			if (move < 0.f) {
				const float shoulder = SmoothStep(92.f, 100.f, p.z);
				move *= 1 - SmoothStep(7.f + 5.f * shoulder, 17.f + 2.f * shoulder, std::fabs(p.x));
			}
			p.y += move * w;
			if (w > 0.5f)
				if (int i, k; Grid::Cell(p.x, p.z, i, k))
					p.y = std::max(p.y, a_surface.g.at(i, k) + a_p.margin * 0.5f);
			moved += front > 0.01f;
		}
		return moved;
	}
}
