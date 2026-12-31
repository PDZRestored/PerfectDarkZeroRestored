// (Mon 7 Dec, TRACK B, steps 4 and 5) One light per glowing object, a light list per area: see the header.
#include "native_pt_glow_objects_Mon07Dec.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numeric>
#include <unordered_map>

namespace pdz::native::pt::gobj
{
  namespace
  {
    struct V3
    {
      float x, y, z;
    };
    inline V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
    inline float Len(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
    struct PosKey
    {
      uint32_t x, y, z;
      bool operator==(const PosKey &o) const { return x == o.x && y == o.y && z == o.z; }
    };
    struct PosHash
    {
      size_t operator()(const PosKey &k) const
      {
        uint64_t h = k.x * 0x9E3779B185EBCA87ull;
        h ^= (h >> 29) + k.y * 0xC2B2AE3D27D4EB4Full;
        h ^= (h >> 31) + k.z * 0x165667B19E3779F9ull;
        return size_t(h ^ (h >> 32));
      }
    };
    uint32_t Find(std::vector<uint32_t> &p, uint32_t i)
    {
      while (p[i] != i)
      {
        p[i] = p[p[i]];
        i = p[i];
      }
      return i;
    }
    struct Tri
    {
      uint32_t piece, prim, comp;
      float area;
      V3 c;
    };
    struct Obj
    {
      uint32_t piece = 0;
      std::vector<uint32_t> tris; // (indices into the triangles' list)
      double area = 0.0, cx = 0.0, cy = 0.0, cz = 0.0;
      float radius = 0.0f;
    };
    inline void Put(std::vector<uint8_t> &b, size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
    inline void PutF(std::vector<uint8_t> &b, size_t at, float v) { std::memcpy(b.data() + at, &v, 4); }
    inline uint32_t Get(const std::vector<uint8_t> &b, size_t at)
    {
      uint32_t v;
      std::memcpy(&v, b.data() + at, 4);
      return v;
    }
    inline float GetF(const std::vector<uint8_t> &b, size_t at)
    {
      float v;
      std::memcpy(&v, b.data() + at, 4);
      return v;
    }
    // Rare's glow colour as light (PfDec(emis x strength)), its luminance
    float LightLum(const float *emis, const float *t, float exponent, float strength)
    {
      float l[3];
      for (int c = 0; c < 3; ++c)
      {
        const float v = std::max(emis[c] * strength, 0.0f);
        l[c] = (exponent > 1.0f ? std::pow(v, exponent) : v) * (t ? t[c] : 1.0f);
      }
      return 0.2126f * l[0] + 0.7152f * l[1] + 0.0722f * l[2];
    }
  } // namespace

  void Build(const Input &in, Built &out)
  {
    const auto t0 = std::chrono::steady_clock::now();
    out = Built{};
    // every triangle with an area, and the triangles of a piece that share a corner joined (the piece's connected parts)
    std::vector<Tri> tris;
    std::vector<uint32_t> parent;
    std::unordered_map<PosKey, uint32_t, PosHash> corner;
    for (size_t pi = 0; pi < in.pieces.size(); ++pi)
    {
      const Piece &p = in.pieces[pi];
      if (uint64_t(p.first + uint64_t(p.tris) * 3) * kVertexBytes > in.verts.size())
      {
        continue;
      }
      corner.clear();
      corner.reserve(size_t(p.tris) * 2);
      for (uint32_t t = 0; t < p.tris; ++t)
      {
        V3 v[3];
        PosKey k[3];
        for (int c = 0; c < 3; ++c)
        {
          const uint8_t *src = in.verts.data() + (size_t(p.first) + size_t(t) * 3 + c) * kVertexBytes;
          std::memcpy(&v[c], src, 12);
          std::memcpy(&k[c], src, 12);
        }
        const float a = 0.5f * Len(Cross(Sub(v[1], v[0]), Sub(v[2], v[0])));
        if (!(a > 1e-4f) || a > 1e9f)
        {
          continue;
        }
        const uint32_t id = uint32_t(tris.size());
        tris.push_back({uint32_t(pi), t, id, a, {(v[0].x + v[1].x + v[2].x) / 3.0f, (v[0].y + v[1].y + v[2].y) / 3.0f, (v[0].z + v[1].z + v[2].z) / 3.0f}});
        parent.push_back(id);
        for (int c = 0; c < 3; ++c)
        {
          auto [it, fresh] = corner.try_emplace(k[c], id);
          if (!fresh)
          {
            const uint32_t ra = Find(parent, it->second), rb = Find(parent, id);
            if (ra != rb)
            {
              parent[rb] = ra;
            }
          }
        }
      }
    }
    for (uint32_t i = 0; i < tris.size(); ++i)
    {
      tris[i].comp = Find(parent, i);
    }
    {
      std::vector<uint32_t> roots;
      roots.reserve(tris.size());
      for (const Tri &t : tris)
      {
        roots.push_back(t.comp);
      }
      std::sort(roots.begin(), roots.end());
      out.connected = uint32_t(std::unique(roots.begin(), roots.end()) - roots.begin());
    }
    // an object = a connected part, cut into lengths of cut_cm (by its triangles' centres); too many objects: longer
    // lengths, and from 7 m up the connected parts no longer count (far, crowded pieces are grouped by place alone)
    std::vector<Obj> objs;
    float cut = 350.0f;
    for (int round = 0; round < 12; ++round, cut *= 1.5f)
    {
      objs.clear();
      struct Key
      {
        uint32_t piece, comp;
        int32_t x, y, z;
        bool operator==(const Key &o) const { return piece == o.piece && comp == o.comp && x == o.x && y == o.y && z == o.z; }
      };
      struct KeyHash
      {
        size_t operator()(const Key &k) const
        {
          uint64_t h = (uint64_t(k.piece) << 32 | k.comp) * 0x9E3779B185EBCA87ull;
          h ^= (h >> 29) + uint32_t(k.x) * 0xC2B2AE3D27D4EB4Full;
          h ^= (h >> 31) + uint32_t(k.y) * 0x165667B19E3779F9ull;
          h ^= (h >> 30) + uint32_t(k.z) * 0x27D4EB2F165667C5ull;
          return size_t(h ^ (h >> 32));
        }
      };
      std::unordered_map<Key, uint32_t, KeyHash> at;
      const bool by_place = cut >= 700.0f;
      for (uint32_t i = 0; i < tris.size(); ++i)
      {
        const Tri &t = tris[i];
        const Key k{t.piece, by_place ? 0u : t.comp, int32_t(std::floor(t.c.x / cut)), int32_t(std::floor(t.c.y / cut)), int32_t(std::floor(t.c.z / cut))};
        auto [it, fresh] = at.try_emplace(k, uint32_t(objs.size()));
        if (fresh)
        {
          objs.emplace_back();
          objs.back().piece = t.piece;
        }
        Obj &o = objs[it->second];
        o.tris.push_back(i);
        o.area += t.area;
        o.cx += double(t.area) * t.c.x;
        o.cy += double(t.area) * t.c.y;
        o.cz += double(t.area) * t.c.z;
      }
      if (objs.size() <= kMostObjects)
      {
        break;
      }
    }
    out.cut_cm = cut;
    // (a steady order: by piece, then by place)
    for (Obj &o : objs)
    {
      o.cx /= o.area;
      o.cy /= o.area;
      o.cz /= o.area;
    }
    std::sort(objs.begin(), objs.end(), [](const Obj &a, const Obj &b) {
      return a.piece != b.piece ? a.piece < b.piece : a.cx != b.cx ? a.cx < b.cx : a.cy != b.cy ? a.cy < b.cy : a.cz < b.cz;
    });
    for (Obj &o : objs)
    {
      const Piece &p = in.pieces[o.piece];
      float r2 = 0.0f;
      for (uint32_t ti : o.tris)
      {
        for (int c = 0; c < 3; ++c)
        {
          V3 v;
          std::memcpy(&v, in.verts.data() + (size_t(p.first) + size_t(tris[ti].prim) * 3 + c) * kVertexBytes, 12);
          const V3 d = Sub(v, V3{float(o.cx), float(o.cy), float(o.cz)});
          r2 = std::max(r2, d.x * d.x + d.y * d.y + d.z * d.z);
        }
      }
      o.radius = std::sqrt(r2);
    }
    // the buffer
    const uint32_t n = uint32_t(objs.size());
    const uint32_t bm_words = (in.geos + 31) / 32;
    const uint32_t bm_off = kHeadBytes, obj_off = bm_off + bm_words * 4, tri_off = obj_off + n * kObjectBytes;
    const uint32_t gcdf_off = tri_off + uint32_t(tris.size()) * 8;
    out.bytes.assign(size_t(gcdf_off) + size_t(n) * 4, 0);
    std::vector<uint8_t> &b = out.bytes;
    Put(b, 0, n);
    Put(b, 4, bm_off);
    Put(b, 8, in.geos);
    Put(b, 12, obj_off);
    Put(b, 16, tri_off);
    Put(b, 20, 0);
    Put(b, 24, 0);
    Put(b, 28, gcdf_off);
    for (const Piece &p : in.pieces)
    {
      if (p.gi < in.geos)
      {
        const size_t w = bm_off + size_t(p.gi >> 5) * 4;
        Put(b, w, Get(b, w) | (1u << (p.gi & 31u)));
      }
    }
    double total = 0.0;
    std::vector<double> weight(n);
    for (uint32_t j = 0; j < n; ++j)
    {
      weight[j] = double(LightLum(in.pieces[objs[j].piece].emis, nullptr, in.exponent, in.strength)) * objs[j].area;
      total += weight[j];
    }
    uint32_t tri_at = 0;
    double run = 0.0;
    out.piece_of.resize(n);
    for (uint32_t j = 0; j < n; ++j)
    {
      const Obj &o = objs[j];
      const size_t r = obj_off + size_t(j) * kObjectBytes;
      PutF(b, r, float(o.cx));
      PutF(b, r + 4, float(o.cy));
      PutF(b, r + 8, float(o.cz));
      PutF(b, r + 12, float(o.area));
      Put(b, r + 16, in.pieces[o.piece].gi);
      Put(b, r + 20, tri_at);
      Put(b, r + 24, uint32_t(o.tris.size()));
      PutF(b, r + 28, total > 0.0 ? float(weight[j] / total) : 1.0f / float(n));
      PutF(b, r + 32, 1.0f);
      PutF(b, r + 36, 1.0f);
      PutF(b, r + 40, 1.0f);
      PutF(b, r + 44, o.radius);
      double arun = 0.0;
      for (size_t k = 0; k < o.tris.size(); ++k)
      {
        arun += tris[o.tris[k]].area;
        Put(b, tri_off + size_t(tri_at) * 8, tris[o.tris[k]].prim);
        PutF(b, tri_off + size_t(tri_at) * 8 + 4, k + 1 == o.tris.size() ? 1.0f : float(arun / o.area));
        ++tri_at;
      }
      run += total > 0.0 ? weight[j] / total : 1.0 / double(n);
      PutF(b, gcdf_off + size_t(j) * 4, j + 1 == n ? 1.0f : float(run));
      out.piece_of[j] = o.piece;
    }
    out.objects = n;
    out.triangles = uint32_t(tris.size());
    out.pieces = uint32_t(in.pieces.size());
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  }

  namespace
  {
    // the objects as the areas see them: centre, radius, their glow x area (with the measured mean glow map)
    struct AreaObj
    {
      float c[3], r, power;
    };
    std::vector<AreaObj> AreaObjects(const Input &in, const Built &bt, double &total)
    {
      const std::vector<uint8_t> &b = bt.bytes;
      const uint32_t n = bt.objects, obj_off = Get(b, 12);
      std::vector<AreaObj> os(n);
      total = 0.0;
      for (uint32_t j = 0; j < n; ++j)
      {
        const size_t r = obj_off + size_t(j) * kObjectBytes;
        AreaObj &o = os[j];
        o.c[0] = GetF(b, r);
        o.c[1] = GetF(b, r + 4);
        o.c[2] = GetF(b, r + 8);
        o.r = GetF(b, r + 44);
        const float t[3] = {GetF(b, r + 32), GetF(b, r + 36), GetF(b, r + 40)};
        o.power = LightLum(in.pieces[bt.piece_of[j]].emis, t, in.exponent, in.strength) * GetF(b, r + 12);
        if (!(o.power > 0.0f) || !std::isfinite(o.power))
        {
          o.power = 0.0f;
        }
        total += o.power;
      }
      return os;
    }
  } // namespace

  void SetShares(const Input &in, Built &bt)
  {
    std::vector<uint8_t> &b = bt.bytes;
    const uint32_t n = bt.objects;
    if (n == 0 || b.size() < kHeadBytes)
    {
      return;
    }
    const uint32_t obj_off = Get(b, 12), gcdf_off = Get(b, 28);
    double total = 0.0;
    const std::vector<AreaObj> os = AreaObjects(in, bt, total);
    double run = 0.0;
    for (uint32_t j = 0; j < n; ++j)
    {
      const double p = total > 0.0 ? os[j].power / total : 1.0 / double(n);
      run += p;
      PutF(b, obj_off + size_t(j) * kObjectBytes + 28, float(p));
      PutF(b, gcdf_off + size_t(j) * 4, j + 1 == n ? 1.0f : float(run));
    }
  }

  void KindShares(const Input &in, Built &bt, bool drop, double out[4])
  {
    out[0] = out[1] = out[2] = out[3] = 0.0;
    std::vector<uint8_t> &b = bt.bytes;
    if (bt.objects == 0 || b.size() < kHeadBytes)
    {
      return;
    }
    const uint32_t obj_off = Get(b, 12);
    double total = 0.0;
    const std::vector<AreaObj> os = AreaObjects(in, bt, total);
    for (uint32_t j = 0; j < bt.objects; ++j)
    {
      const uint32_t f = in.pieces[bt.piece_of[j]].flags;
      const int kind = (f & 512u) ? 1 : (f & 128u) ? 2 : (f & 34u) == 34u ? 3 : 0;
      out[kind] += os[j].power;
      if (drop && (kind == 1 || kind == 2))
      {
        const float zero[3] = {0.0f, 0.0f, 0.0f};
        std::memcpy(b.data() + obj_off + size_t(j) * kObjectBytes + 32, zero, 12);
      }
    }
  }

  void PutListsHeader(uint8_t *buffer, uint32_t at)
  {
    const uint32_t v[4] = {at, at + kListGrids * 32 + kListCells * 8, kListGrids, at + kListGrids * 32};
    std::memcpy(buffer + 20, &v[0], 4);
    std::memcpy(buffer + 24, &v[1], 4);
    std::memcpy(buffer + 32, &v[2], 4);
    std::memcpy(buffer + 36, &v[3], 4);
  }

  void BuildLists(const Input &in, const Built &bt, const float centre[3], Lists &out)
  {
    const auto t0 = std::chrono::steady_clock::now();
    out = Lists{};
    std::memcpy(out.centre, centre, 12);
    const uint32_t n = bt.objects;
    if (n == 0 || bt.bytes.size() < kHeadBytes)
    {
      return;
    }
    double total = 0.0;
    const std::vector<AreaObj> os = AreaObjects(in, bt, total);
    const uint32_t dim[3] = {kListDimX, kListDimY, kListDimZ};
    constexpr uint32_t kBlock = 4;   // a block of 4 x 4 x 4 areas shares one short list of objects to look at
    constexpr size_t kLook = 192;    // the objects a block's areas look at (the largest by their light at the block)
    std::vector<uint32_t> head(size_t(kListCells) * 2, 0u);
    std::vector<uint32_t> ref_obj;
    std::vector<float> ref_cdf;
    ref_obj.reserve(size_t(kListCells) * 12);
    ref_cdf.reserve(size_t(kListCells) * 12);
    std::vector<std::pair<float, uint32_t>> look, w;
    look.reserve(n);
    w.reserve(kLook);
    out.bytes.assign(size_t(kListGrids) * 32, 0);
    for (uint32_t g = 0; g < kListGrids; ++g)
    {
      const float cell = kListCellCm * std::pow(4.0f, float(g)), block = cell * float(kBlock);
      float lo[3];
      for (int a = 0; a < 3; ++a)
      {
        // (the corner on a whole block of the world, so a rebuilt grid's areas are the same areas)
        lo[a] = (std::floor(centre[a] / block + 0.5f) - float(dim[a] / kBlock / 2)) * block;
      }
      const float inv = 1.0f / cell;
      std::memcpy(out.bytes.data() + size_t(g) * 32, lo, 12);
      std::memcpy(out.bytes.data() + size_t(g) * 32 + 12, &inv, 4);
      const uint32_t tail[4] = {dim[0], dim[1], dim[2], g * kListDimX * kListDimY * kListDimZ};
      std::memcpy(out.bytes.data() + size_t(g) * 32 + 16, tail, 16);
      const float half = 0.5f * cell * 1.7320508f, bhalf = 0.5f * block * 1.7320508f, least = 0.5f * cell;
      for (uint32_t bz = 0; bz < dim[2] / kBlock; ++bz)
      {
        for (uint32_t by = 0; by < dim[1] / kBlock; ++by)
        {
          for (uint32_t bx = 0; bx < dim[0] / kBlock; ++bx)
          {
            const float bc[3] = {lo[0] + (float(bx) + 0.5f) * block, lo[1] + (float(by) + 0.5f) * block, lo[2] + (float(bz) + 0.5f) * block};
            look.clear();
            for (uint32_t j = 0; j < n; ++j)
            {
              const AreaObj &o = os[j];
              if (!(o.power > 0.0f))
              {
                continue;
              }
              const float dx = o.c[0] - bc[0], dy = o.c[1] - bc[1], dz = o.c[2] - bc[2];
              const float d = std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - o.r - bhalf, least);
              look.emplace_back(o.power / (d * d), j);
            }
            if (look.size() > kLook)
            {
              std::nth_element(look.begin(), look.begin() + kLook, look.end(), [](const auto &l, const auto &r) { return l.first > r.first; });
              look.resize(kLook);
            }
            for (uint32_t z = bz * kBlock; z < (bz + 1) * kBlock; ++z)
            {
              for (uint32_t y = by * kBlock; y < (by + 1) * kBlock; ++y)
              {
                for (uint32_t x = bx * kBlock; x < (bx + 1) * kBlock; ++x)
                {
                  const float c[3] = {lo[0] + (float(x) + 0.5f) * cell, lo[1] + (float(y) + 0.5f) * cell, lo[2] + (float(z) + 0.5f) * cell};
                  w.clear();
                  for (const auto &lk : look)
                  {
                    const AreaObj &o = os[lk.second];
                    const float dx = o.c[0] - c[0], dy = o.c[1] - c[1], dz = o.c[2] - c[2];
                    // (the nearest the object can be to a point of the area; never nearer than half an area)
                    const float d = std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - o.r - half, least);
                    w.emplace_back(o.power / (d * d), lk.second);
                  }
                  const uint32_t ci = tail[3] + (z * dim[1] + y) * dim[0] + x;
                  head[size_t(ci) * 2] = uint32_t(ref_obj.size());
                  if (w.empty())
                  {
                    ++out.empty;
                    continue;
                  }
                  const size_t keep = std::min<size_t>(w.size(), kListMost);
                  std::partial_sort(w.begin(), w.begin() + keep, w.end(), [](const auto &l, const auto &r) { return l.first > r.first; });
                  double kept = 0.0;
                  for (size_t k = 0; k < keep; ++k)
                  {
                    kept += w[k].first;
                  }
                  // (the pick's shares never under 5 % of an even share: an object the estimate thinks small is still found)
                  const double floor_w = 0.05 * kept / double(keep);
                  double all = 0.0;
                  for (size_t k = 0; k < keep; ++k)
                  {
                    all += std::max(double(w[k].first), floor_w);
                  }
                  double run = 0.0;
                  for (size_t k = 0; k < keep; ++k)
                  {
                    run += std::max(double(w[k].first), floor_w) / all;
                    ref_obj.push_back(w[k].second);
                    ref_cdf.push_back(k + 1 == keep ? 1.0f : float(run));
                  }
                  head[size_t(ci) * 2 + 1] = uint32_t(keep);
                  out.most = std::max(out.most, uint32_t(keep));
                }
              }
            }
          }
        }
      }
    }
    const size_t cell_at = out.bytes.size(), idx_at = cell_at + size_t(kListCells) * 8;
    out.bytes.resize(idx_at + ref_obj.size() * 8, 0);
    std::memcpy(out.bytes.data() + cell_at, head.data(), size_t(kListCells) * 8);
    for (size_t k = 0; k < ref_obj.size(); ++k)
    {
      Put(out.bytes, idx_at + k * 8, ref_obj[k]);
      PutF(out.bytes, idx_at + k * 8 + 4, ref_cdf[k]);
    }
    {
      // (the log) the centre's own area in the finest grid
      float lo[3];
      std::memcpy(lo, out.bytes.data(), 12);
      uint32_t ci[3];
      for (int a = 0; a < 3; ++a)
      {
        ci[a] = uint32_t(std::clamp((centre[a] - lo[a]) / kListCellCm, 0.0f, float(dim[a] - 1)));
      }
      const uint32_t c = (ci[2] * dim[1] + ci[1]) * dim[0] + ci[0];
      const uint32_t first = head[size_t(c) * 2], count = head[size_t(c) * 2 + 1];
      float before = 0.0f;
      for (uint32_t k = 0; k < count && k < 8; ++k)
      {
        out.top_obj[k] = ref_obj[first + k];
        out.top_share[k] = ref_cdf[first + k] - before;
        before = ref_cdf[first + k];
        out.top = k + 1;
      }
    }
    out.cells = kListCells;
    out.refs = uint32_t(ref_obj.size());
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  }
} // namespace pdz::native::pt::gobj
