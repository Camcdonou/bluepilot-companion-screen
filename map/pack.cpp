// Packs an OpenStreetMap extract into one small file with what Tiny Tina's map view draws: roads, houses, parks and water.
// app/area.cpp reads it, from /data/tina/map on Tina's card. This part runs on a computer:
//
//   c++ -std=c++20 -O2 -o pack pack.cpp -lz && ./pack michigan-latest.osm.pbf map
//
// The extract is a whole state from download.geofabrik.de. The data is (c) OpenStreetMap contributors, ODbL.
//
// Everything lies on one grid of 0.000005 degrees (about half a metre), in squares of 0.01 degree:
//   "TINAMAP1", u32 squares, u32 bytes of names
//   squares x { u32 key, u32 offset, u32 bytes }, by key = (row + 18000) * 36000 + column + 18000
//   the names: u8 length, name, 0x1f, ref
//   the squares; points are i16 east, i16 north from its south-west corner:
//     u16 n x { u8 class 0..4 | 8 one way | 16 ramp, u32 name (0xffffffff none), u16 n, points }   roads
//     u16 n x { u8 1 park, 2 water, 3 building, 4 land in water; u16 n, points }                    areas
//     u16 n x { u8 metres wide, u16 n, points }                                                     streams
//     u16 n x { i16 east, i16 north, u8 half length, u8 half width (quarter metres), u8 angle (256 is 180 degrees) }  houses
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using std::string_view;
struct Reader {  // protobuf, just enough of it
  const uint8_t *p, *end;
  explicit Reader(string_view s) : p((const uint8_t*)s.data()), end(p + s.size()) {}
  bool more() const { return p < end; }
  uint64_t number() { uint64_t v = 0; for (int s = 0; p < end && s < 64; s += 7) { const uint8_t b = *p++; v |= (uint64_t)(b & 127) << s; if (!(b & 128)) break; } return v; }
  int64_t sign() { const uint64_t v = number(); return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }
  string_view bytes() { const uint64_t n = std::min<uint64_t>(number(), (uint64_t)(end - p)); string_view s((const char*)p, n); p += n; return s; }
  int field(int& kind) { const uint64_t k = number(); kind = (int)(k & 7); return (int)(k >> 3); }
  void skip(int kind) { if (kind == 0) number(); else if (kind == 1) p = std::min(p + 8, end); else if (kind == 2) bytes(); else if (kind == 5) p = std::min(p + 4, end); else p = end; }
};

struct P { int x, y; bool operator==(const P& o) const { return x == o.x && y == o.y; } };  // the grid: east, north
using Line = std::vector<P>;
static const int SQUARE = 2000;
static const double UNIT = 0.5527;  // metres north in a step
static double east(int y) { return UNIT * 1.0071 * cos(y * 5e-6 * M_PI / 180); }  // and east

struct Square { std::string road, area, stream, house; int roads = 0, areas = 0, streams = 0, houses = 0; };
static std::map<uint32_t, Square> squares;
static int down(int v) { return v >= 0 ? v / SQUARE : -((SQUARE - 1 - v) / SQUARE); }
static Square& square(int cx, int cy) { return squares[(uint32_t)((cy + 18000) * 36000 + cx + 18000)]; }
template <class T> static void put(std::string& s, T v) { s.append((const char*)&v, sizeof v); }
static bool points(std::string& s, const Line& l, int cx, int cy) {
  for (const P& p : l) if (std::abs(p.x - cx * SQUARE) > 32000 || std::abs(p.y - cy * SQUARE) > 32000) return false;
  put(s, (uint16_t)l.size());
  for (const P& p : l) { put(s, (int16_t)(p.x - cx * SQUARE)); put(s, (int16_t)(p.y - cy * SQUARE)); }
  return true;
}

static double area(const Line& l) {  // m2
  double a = 0;
  for (size_t i = 0; i < l.size(); i++) { const P &p = l[i], &q = l[(i + 1) % l.size()]; a += (double)(p.x - l[0].x) * (q.y - l[0].y) - (double)(q.x - l[0].x) * (p.y - l[0].y); }
  return fabs(a) / 2 * UNIT * east(l[0].y);
}
static Line simpler(const Line& l, double metres, const std::function<bool(size_t)>& keep = {}) {  // Douglas and Peucker
  if (l.size() < 3) return l;
  std::vector<char> in(l.size(), 0);
  in[0] = in.back() = 1;
  const double kx = east(l[0].y);
  const std::function<void(size_t, size_t)> cut = [&](size_t a, size_t b) {
    if (b - a < 2) return;
    const double dx = (l[b].x - l[a].x) * kx, dy = (l[b].y - l[a].y) * UNIT, n = dx * dx + dy * dy;
    double most = 0; size_t at = a;
    for (size_t i = a + 1; i < b; i++) {
      const double x = (l[i].x - l[a].x) * kx, y = (l[i].y - l[a].y) * UNIT, u = n > 0 ? std::clamp((x * dx + y * dy) / n, 0.0, 1.0) : 0, d = hypot(x - u * dx, y - u * dy);
      if (d > most) { most = d; at = i; }
    }
    if (most > metres) { in[at] = 1; cut(a, at); cut(at, b); }
  };
  size_t from = 0;
  for (size_t i = 1; i < l.size(); i++) if (i + 1 == l.size() || (keep && keep(i))) { in[i] = 1; cut(from, i); from = i; }
  Line out;
  for (size_t i = 0; i < l.size(); i++) if (in[i]) out.push_back(l[i]);
  return out;
}

static Line side(const Line& l, bool x, int at, bool above) {  // what lies on one side of a line
  Line out;
  const auto v = [&](const P& p) { return (above ? 1 : -1) * ((x ? p.x : p.y) - at); };
  for (size_t i = 0; i < l.size(); i++) {
    const P &a = l[i], &b = l[(i + 1) % l.size()];
    const int va = v(a), vb = v(b);
    if (va >= 0) out.push_back(a);
    if ((va < 0) != (vb < 0)) { const double u = (double)va / (va - vb); out.push_back({(int)lround(a.x + u * (b.x - a.x)), (int)lround(a.y + u * (b.y - a.y))}); }
  }
  return out;
}
static void addArea(int kind, Line l) {
  if (l.size() > 1 && l[0] == l.back()) l.pop_back();
  if (l.size() < 3) return;
  int x0 = l[0].x, x1 = x0, y0 = l[0].y, y1 = y0;
  for (const P& p : l) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
  for (int cx = down(x0); cx <= down(x1); cx++) {
    const Line strip = side(side(l, true, cx * SQUARE - 2, true), true, (cx + 1) * SQUARE + 2, false);
    if (strip.size() < 3) continue;
    for (int cy = down(y0); cy <= down(y1); cy++) {
      const Line part = side(side(strip, false, cy * SQUARE - 2, true), false, (cy + 1) * SQUARE + 2, false);
      if (part.size() < 3 || part.size() > 60000 || area(part) < 20) continue;
      Square& s = square(cx, cy);
      std::string t(1, (char)kind);
      if (points(t, part, cx, cy)) { s.area += t; s.areas++; }
    }
  }
}
template <class F> static void addLine(const Line& l, F add) {  // cut where it goes from one square into the next
  Line fine;
  for (size_t i = 0; i < l.size(); i++) {
    if (i) { const P a = l[i - 1], b = l[i]; const int n = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y)) / 1500 + 1; for (int k = 1; k < n; k++) fine.push_back({a.x + (int)((int64_t)(b.x - a.x) * k / n), a.y + (int)((int64_t)(b.y - a.y) * k / n)}); }
    if (fine.empty() || !(fine.back() == l[i])) fine.push_back(l[i]);
  }
  Line run;
  int cx = 0, cy = 0;
  for (size_t i = 0; i + 1 < fine.size(); i++) {
    const int nx = down((fine[i].x + fine[i + 1].x) / 2), ny = down((fine[i].y + fine[i + 1].y) / 2);
    if (!run.empty() && (nx != cx || ny != cy)) { add(square(cx, cy), run, cx, cy); run.clear(); }
    if (run.empty()) { run.push_back(fine[i]); cx = nx; cy = ny; }
    run.push_back(fine[i + 1]);
  }
  if (run.size() > 1) add(square(cx, cy), run, cx, cy);
}
static size_t boxes = 0, shapes = 0;
static void addBuilding(Line l) {
  if (l.size() > 1 && l[0] == l.back()) l.pop_back();
  if (l.size() < 3) return;
  const double big = area(l), kx = east(l[0].y);
  if (big < 28) return;  // a shed
  if (big > 600) { l.push_back(l[0]); addArea(3, simpler(l, 1.2)); shapes++; return; }
  double least = 1e18, mx = 0, my = 0, hl = 0, hw = 0, turn = 0;
  for (size_t i = 0; i < l.size(); i++) {  // the tightest box around it, along one of its walls
    const P &a = l[i], &b = l[(i + 1) % l.size()];
    const double dx = (b.x - a.x) * kx, dy = (b.y - a.y) * UNIT, n = hypot(dx, dy);
    if (n < 0.5) continue;
    const double ux = dx / n, uy = dy / n;
    double u0 = 1e9, u1 = -1e9, v0 = 1e9, v1 = -1e9;
    for (const P& p : l) { const double x = (p.x - l[0].x) * kx, y = (p.y - l[0].y) * UNIT, u = x * ux + y * uy, v = y * ux - x * uy; u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, v); v1 = std::max(v1, v); }
    const double s = (u1 - u0) * (v1 - v0);
    if (s < least) { least = s; const double u = (u0 + u1) / 2, v = (v0 + v1) / 2; mx = u * ux - v * uy; my = u * uy + v * ux; hl = (u1 - u0) / 2; hw = (v1 - v0) / 2; turn = atan2(uy, ux); }
  }
  if (least > 1e17) return;
  const double k = sqrt(big / least);  // as big as the house is
  const int x = l[0].x + (int)lround(mx / kx), y = l[0].y + (int)lround(my / UNIT), cx = down(x), cy = down(y);
  Square& s = square(cx, cy);
  put(s.house, (int16_t)(x - cx * SQUARE)); put(s.house, (int16_t)(y - cy * SQUARE));
  put(s.house, (uint8_t)std::clamp(lround(hl * k * 4), 1L, 255L)); put(s.house, (uint8_t)std::clamp(lround(hw * k * 4), 1L, 255L));
  put(s.house, (uint8_t)((int)lround((turn + 2 * M_PI) / M_PI * 256) & 255));
  s.houses++; boxes++;
}

struct Tags {
  std::vector<std::pair<string_view, string_view>> all;
  string_view operator[](string_view k) const { for (const auto& t : all) if (t.first == k) return t.second; return {}; }
};
static int areaKind(const Tags& t) {
  const string_view natural = t["natural"], landuse = t["landuse"], leisure = t["leisure"];
  if (natural == "water" || t["waterway"] == "riverbank" || landuse == "reservoir" || landuse == "basin") return 2;
  if (leisure == "park" || leisure == "golf_course" || leisure == "nature_reserve" || landuse == "cemetery" || landuse == "recreation_ground" || landuse == "forest" || landuse == "village_green" || natural == "wood") return 1;
  return !t["building"].empty() && t["building"] != "no" && t["building"] != "roof" ? 3 : 0;
}
static int roadClass(const Tags& t, bool& ramp) {
  string_view h = t["highway"];
  ramp = h.size() > 5 && h.substr(h.size() - 5) == "_link";
  if (ramp) return 2;
  if (h == "motorway" || h == "trunk") return 4;
  if (h == "primary" || h == "secondary") return 3;
  if (h == "tertiary") return 2;
  if (h == "residential" || h == "unclassified" || h == "living_street") return 1;
  return h == "service" && t["service"].empty() && t["access"] != "private" ? 0 : -1;
}

int main(int n, char** v) {
  if (n != 3) { fprintf(stderr, "pack <extract.osm.pbf> <out>\n"); return 1; }
  std::vector<int64_t> ids; std::vector<P> at; std::vector<uint8_t> used;
  std::unordered_map<int64_t, std::vector<int64_t>> member;     // ways that are part of a bigger area
  struct Whole { int kind; std::vector<int64_t> outer, inner; };
  std::vector<Whole> wholes;
  std::unordered_map<int64_t, char> wanted;
  struct Road { int cls; uint32_t name; std::vector<uint32_t> nodes; };
  std::vector<Road> roads;
  std::string names; std::unordered_map<std::string, uint32_t> nameAt;
  const auto find = [&](int64_t id) { const auto i = std::lower_bound(ids.begin(), ids.end(), id); return i != ids.end() && *i == id ? (int64_t)(i - ids.begin()) : -1; };

  for (int pass = 0; pass < 2; pass++) {  // the relations first, to know which ways they need
    FILE* f = fopen(v[1], "rb");
    if (!f) { perror(v[1]); return 1; }
    uint8_t size[4]; std::string head, blob, raw;
    while (fread(size, 1, 4, f) == 4) {
      const uint32_t hs = (uint32_t)size[0] << 24 | size[1] << 16 | size[2] << 8 | size[3];
      if (hs > 65536) { fprintf(stderr, "not a map\n"); return 1; }
      head.resize(hs); if (fread(head.data(), 1, hs, f) != hs) return 1;
      string_view type; uint64_t bytes = 0; int k;
      for (Reader r(head); r.more();) { const int i = r.field(k); if (i == 1) type = r.bytes(); else if (i == 3) bytes = r.number(); else r.skip(k); }
      if (bytes > 64u << 20) return 1;
      blob.resize(bytes); if (fread(blob.data(), 1, bytes, f) != bytes) return 1;
      if (type != "OSMData") continue;
      uint64_t rawSize = 0; string_view z; raw.clear();
      for (Reader r(blob); r.more();) { const int i = r.field(k); if (i == 1) raw = r.bytes(); else if (i == 2) rawSize = r.number(); else if (i == 3) z = r.bytes(); else r.skip(k); }
      if (!z.empty()) { if (rawSize > 64u << 20) return 1; raw.resize(rawSize); uLongf got = rawSize; if (uncompress((Bytef*)raw.data(), &got, (const Bytef*)z.data(), z.size()) != Z_OK) return 1; raw.resize(got); }
      std::vector<string_view> text, groups; int64_t grain = 100, lat0 = 0, lon0 = 0;
      for (Reader r(raw); r.more();) {
        const int i = r.field(k);
        if (i == 1) { for (Reader q(r.bytes()); q.more();) { const int j = q.field(k); if (j == 1) text.push_back(q.bytes()); else q.skip(k); } }
        else if (i == 2) groups.push_back(r.bytes());
        else if (i == 17) grain = (int64_t)r.number(); else if (i == 19) lat0 = (int64_t)r.number(); else if (i == 20) lon0 = (int64_t)r.number(); else r.skip(k);
      }
      const auto tagsOf = [&](string_view ks, string_view vs) { Tags t; for (Reader a(ks), b(vs); a.more() && b.more();) { const uint64_t x = a.number(), y = b.number(); if (x < text.size() && y < text.size()) t.all.push_back({text[x], text[y]}); } return t; };
      const auto grid = [&](int64_t lon, int64_t lat) { return P{(int)llround((double)(lon0 + grain * lon) / 5000), (int)llround((double)(lat0 + grain * lat) / 5000)}; };  // from 1e-9 degrees
      for (string_view g : groups) for (Reader r(g); r.more();) {
        const int what = r.field(k);
        if (k != 2) { r.skip(k); continue; }
        const string_view one = r.bytes();
        if (what == 2 && pass) {
          string_view a, b, c;
          for (Reader q(one); q.more();) { const int i = q.field(k); if (i == 1) a = q.bytes(); else if (i == 8) b = q.bytes(); else if (i == 9) c = q.bytes(); else q.skip(k); }
          int64_t id = 0, lat = 0, lon = 0;
          for (Reader x(a), y(b), w(c); x.more();) { id += x.sign(); lat += y.sign(); lon += w.sign(); ids.push_back(id); at.push_back(grid(lon, lat)); }
        } else if (what == 1 && pass) {
          int64_t id = 0, lat = 0, lon = 0;
          for (Reader q(one); q.more();) { const int i = q.field(k); if (i == 1) id = q.sign(); else if (i == 8) lat = q.sign(); else if (i == 9) lon = q.sign(); else q.skip(k); }
          ids.push_back(id); at.push_back(grid(lon, lat));
        } else if (what == 3 && pass) {
          if (used.empty()) { used.resize(ids.size()); if (!std::is_sorted(ids.begin(), ids.end())) { fprintf(stderr, "its nodes are not in order\n"); return 1; } }
          int64_t id = 0; string_view ks, vs, refs;
          for (Reader q(one); q.more();) { const int i = q.field(k); if (i == 1) id = (int64_t)q.number(); else if (i == 2) ks = q.bytes(); else if (i == 3) vs = q.bytes(); else if (i == 8) refs = q.bytes(); else q.skip(k); }
          const bool part = wanted.count(id);
          if (ks.empty() && !part) continue;
          const Tags t = tagsOf(ks, vs);
          bool ramp = false;
          const int cls = roadClass(t, ramp), kind = cls >= 0 || t["area"] == "no" ? 0 : areaKind(t);
          const string_view w = t["waterway"];
          const int stream = t["tunnel"].empty() ? w == "river" ? 10 : w == "canal" ? 7 : w == "stream" ? 3 : 0 : 0;
          if (cls < 0 && !kind && !stream && !part) continue;
          std::vector<uint32_t> nodes; int64_t ref = 0;
          for (Reader q(refs); q.more();) { ref += q.sign(); if (const int64_t i = find(ref); i >= 0) nodes.push_back((uint32_t)i); }
          if (nodes.size() < 2) continue;
          if (part) { auto& m = member[id]; for (const uint32_t i : nodes) m.push_back(i); }
          if (cls >= 0) {
            const std::string name = std::string(t["name"].substr(0, 60)) + '\x1f' + std::string(t["ref"].substr(0, 20));
            uint32_t where = 0xffffffff;
            if (name.size() > 1) { const auto [i, fresh] = nameAt.try_emplace(name, (uint32_t)names.size()); if (fresh) { names += (char)name.size(); names += name; } where = i->second; }
            const string_view way = t["oneway"];
            const bool single = way == "yes" || way == "1" || way == "-1" || (t["highway"] == "motorway" && way != "no") || t["junction"] == "roundabout";
            if (way == "-1") std::reverse(nodes.begin(), nodes.end());
            for (const uint32_t i : nodes) used[i] = (uint8_t)std::min(255, used[i] + 1);
            used[nodes[0]] = used[nodes.back()] = 255;
            roads.push_back({cls | (single ? 8 : 0) | (ramp ? 16 : 0), where, std::move(nodes)});
            continue;
          }
          Line l; for (const uint32_t i : nodes) l.push_back(at[i]);
          if (kind && nodes[0] == nodes.back()) {
            if (kind == 3) addBuilding(l); else if (area(l) > (kind == 2 ? 300 : 1500)) addArea(kind, simpler(l, 2));
          } else if (stream) addLine(simpler(l, 2), [&](Square& s, const Line& q, int cx, int cy) { std::string x(1, (char)stream); if (points(x, q, cx, cy)) { s.stream += x; s.streams++; } });
        } else if (what == 4 && !pass) {
          string_view ks, vs, roles, mem, types;
          for (Reader q(one); q.more();) { const int i = q.field(k); if (i == 2) ks = q.bytes(); else if (i == 3) vs = q.bytes(); else if (i == 8) roles = q.bytes(); else if (i == 9) mem = q.bytes(); else if (i == 10) types = q.bytes(); else q.skip(k); }
          const Tags t = tagsOf(ks, vs);
          const int kind = t["type"] == "multipolygon" ? areaKind(t) : 0;
          if (!kind) continue;
          Whole w{kind, {}, {}}; int64_t id = 0;
          for (Reader a(roles), b(mem), c(types); b.more();) {
            const uint64_t role = a.number(); id += b.sign();
            if (c.number() != 1) continue;
            const bool inner = role < text.size() && text[role] == "inner";
            if (inner && kind != 2) continue;
            (inner ? w.inner : w.outer).push_back(id); wanted[id] = 1;
          }
          wholes.push_back(std::move(w));
        }
      }
    }
    fclose(f);
  }

  for (const Road& r : roads) {
    Line l; for (const uint32_t i : r.nodes) l.push_back(at[i]);
    addLine(simpler(l, 0.8, [&](size_t i) { return used[r.nodes[i]] > 1; }), [&](Square& s, const Line& q, int cx, int cy) { std::string x(1, (char)r.cls); put(x, r.name); if (points(x, q, cx, cy)) { s.road += x; s.roads++; } });
  }
  const auto rings = [&](const std::vector<int64_t>& ways) {  // its ways, end to end
    std::vector<std::vector<int64_t>> open, out;
    for (const int64_t id : ways) if (const auto i = member.find(id); i != member.end()) open.push_back(i->second);
    while (!open.empty()) {
      std::vector<int64_t> r = std::move(open.back()); open.pop_back();
      for (bool grew = true; grew && r.front() != r.back();) {
        grew = false;
        for (size_t i = 0; i < open.size(); i++) {
          auto& o = open[i];
          if (o.back() == r.back()) std::reverse(o.begin(), o.end());
          if (o.front() != r.back()) continue;
          r.insert(r.end(), o.begin() + 1, o.end()); open.erase(open.begin() + (ptrdiff_t)i); grew = true; break;
        }
      }
      if (r.front() == r.back() && r.size() > 3) out.push_back(std::move(r));
    }
    return out;
  };
  for (const Whole& w : wholes) for (const auto* side_ : {&w.outer, &w.inner}) for (const auto& r : rings(*side_)) {
    Line l; for (const int64_t i : r) l.push_back(at[(size_t)i]);
    if (w.kind == 3) addBuilding(l); else if (area(l) > 1500) addArea(side_ == &w.inner ? 4 : w.kind, simpler(l, 2));
  }

  FILE* out = fopen(v[2], "wb");
  if (!out) { perror(v[2]); return 1; }
  std::string index, body;
  const uint32_t begin = (uint32_t)(16 + squares.size() * 12 + names.size());
  size_t nr = 0, na = 0, most = 0;
  for (auto& [key, s] : squares) {
    std::string one;
    put(one, (uint16_t)std::min(s.roads, 65535)); one += s.road; put(one, (uint16_t)std::min(s.areas, 65535)); one += s.area; put(one, (uint16_t)std::min(s.streams, 65535)); one += s.stream; put(one, (uint16_t)std::min(s.houses, 65535)); one += s.house;
    put(index, key); put(index, (uint32_t)(begin + body.size())); put(index, (uint32_t)one.size()); body += one;
    nr += (size_t)s.roads; na += (size_t)s.areas; most = std::max(most, (size_t)s.houses);
  }
  std::string top = "TINAMAP1"; put(top, (uint32_t)squares.size()); put(top, (uint32_t)names.size());
  const bool ok = fwrite(top.data(), 1, top.size(), out) == top.size() && fwrite(index.data(), 1, index.size(), out) == index.size() && fwrite(names.data(), 1, names.size(), out) == names.size() && fwrite(body.data(), 1, body.size(), out) == body.size();
  if (fclose(out) || !ok) { perror(v[2]); return 1; }
  printf("%zu squares, %zu road pieces, %zu houses, %zu big buildings, %zu area pieces; %.1f MB, most houses in one %zu\n", squares.size(), nr, boxes, shapes, na, (begin + body.size()) / 1e6, most);
}
