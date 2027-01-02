#include "map.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <iterator>

#include "team.h"

Team& team() { static Team t; return t; }

// The camera, 170 m up, looks down 38 degrees. a is metres ahead of the truck's nose, r metres to the right.
static const float UP = 170, COS = 0.788011f, SIN = 0.615661f, F = 430, BACK = 0.97f * UP, CX = 967, CY = 160;
static const float NEAREST = -80, FARTHEST = 1000;  // ahead: nothing outside this is drawn
static const float REACH = 1100, MOVED = 300;       // metres around that are read, and after which they are read again
struct Dot { float x, y; };
static Dot see(float a, float r, float z = 0) {
  const float x = a + BACK, k = F / (x * COS + (UP - z) * SIN);
  return {CX + r * k, CY + ((UP - z) * COS - x * SIN) * k};
}

struct Look { Rgb land, road, edge, park, water, roof, wall, label, rim, words, line; };
static const Look NIGHT{{30, 50, 82}, {98, 124, 162}, {22, 38, 64}, {26, 76, 88}, {20, 36, 92}, {62, 82, 126}, {42, 58, 96}, {24, 40, 68}, {150, 172, 204}, WHITE, {64, 224, 232}};
static const Look DAY{{238, 240, 236}, {255, 255, 255}, {196, 204, 214}, {190, 228, 196}, {150, 206, 236}, {222, 226, 232}, {196, 202, 212}, {255, 255, 255}, {150, 160, 172}, {40, 52, 68}, {20, 150, 140}};
static const Rgb MINE_NIGHT{128, 152, 188};
static const float WIDE[5] = {4.5f, 7, 9, 12, 13};  // metres, by the kind of road; wider than they are, to be seen

// ===== where the truck is =====
void MapView::reset() {
  area = nullptr; placed = false; route.clear(); trail.clear(); names.clear(); gone = 0; off = {}; nothing = {1e9f, 1e9f}; pretended = -1e9;
}
void MapView::move(Spot by) {
  at = at + by; nothing = nothing + by;
  for (Spot& s : route) s = s + by;
  for (Spot& s : trail) s = s + by;
  for (Label& l : names) l.at = l.at + by;
}
Spot MapView::onRoute(float s, float* turn) const {
  if (route.empty()) return {};
  for (size_t i = 1; i < route.size(); i++) {
    const Spot d = route[i] - route[i - 1];
    const float n = far(d);
    if (n < 0.01f) continue;
    if (s <= n || i + 1 == route.size()) { if (turn) *turn = atan2f(d.x, d.y); return route[i - 1] + d * (std::min(s, n) / n); }
    s -= n;
  }
  return route.back();
}
static float around(float a) { return a - 2 * (float)M_PI * roundf(a / (2 * (float)M_PI)); }
static std::vector<Spot> rounder(const std::vector<Spot>& p) {  // the corners of a drawn road, cut twice
  std::vector<Spot> a = p;
  for (int k = 0; k < 2 && a.size() > 2; k++) {
    std::vector<Spot> b{a[0]};
    for (size_t i = 0; i + 1 < a.size(); i++) {
      const Spot d = a[i + 1] - a[i];
      const float n = far(d), q = n > 60 ? 15 / n : 0.25f;  // a long straight stays one
      if (i) b.push_back(a[i] + d * q);
      if (i + 2 < a.size()) b.push_back(a[i] + d * (1 - q));
    }
    b.push_back(a.back());
    a = std::move(b);
  }
  return a;
}

void MapView::hear(const Drive& d) {
  const Drive::Here& h = d.here;
  if (placed && heard == h.news) return;
  heard = h.news;
  if (!placed) { reset(); placed = true; lat = h.lat; lon = h.lon; }
  Area from; from.lat = lat; from.lon = lon;
  const Spot is = from.spot(h.lat, h.lon), was = at + off;
  const bool fresh = trail.empty() && route.empty();
  std::vector<Spot> way;
  for (const auto& [e, n] : h.way) way.push_back(is + Spot{e, n});
  route = rounder(way);
  gone = d.mph * 0.44704f * std::clamp(h.age, 0.0f, 2.0f);
  if (route.size() > 1) at = onRoute(gone); else { route.clear(); at = is + Spot{sinf(h.head), cosf(h.head)} * gone; }
  off = was - at;
  if (fresh || far(off) > 60) {  // the first word, or a jump: there right away
    off = {}; trail.clear();
    heading = h.head;
    if (!route.empty()) onRoute(gone, &heading);
  }
}

void MapView::step(const Drive& d, float dt) {
  step_ = dt;
  if (d.mode == Drive::DEMO) { if (placed) reset(); pretend(d); }
  else if (d.mode == Drive::LIVE && d.here.known) {
    if (pretended > -1e8) reset();
    hear(d);
    if (d.reverse) ;  // it says itself where it is
    else if (route.empty()) at = at + Spot{sinf(heading), cosf(heading)} * (d.mph * 0.44704f * dt);
    else gone += d.mph * 0.44704f * dt;
  } else if (d.mode != Drive::LOST && (placed || area)) reset();
  if (!placed && d.mode != Drive::DEMO) {  // only what the camera sees of the road
    at = off = {}; heading = 0; trail.clear(); route.clear();
    if (d.mode != Drive::LIVE) return;
    Drive::Way w; d.wayAhead(w);
    for (int i = 0; i < 160; i += 8) route.push_back({-w[i], (float)i});
    return;
  }

  off = off * std::max(0.0f, 1 - dt * 1.4f);
  float to = heading;
  if (placed && !route.empty()) {
    at = onRoute(gone);
    const Spot a = onRoute(std::max(0.0f, gone - 3)), b = onRoute(gone + 12);
    if (far(b - a) > 1) to = atan2f(b.x - a.x, b.y - a.y);
  } else if (placed) to = d.here.head;
  if (d.mph > 1 || route.empty()) heading = around(heading + around(to - heading) * std::min(1.0f, dt * 3));
  if (trail.empty() || far(at + off - trail.back()) > 5) { trail.push_back(at + off); if (trail.size() > 30) trail.erase(trail.begin()); }
  if (!placed) return;

  // the map around it, read on the side
  if (next.valid()) {
    if (next.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto got = next.get();
    if (got) { move(got->spot(lat, lon)); lat = got->lat; lon = got->lon; area = got; nothing = {1e9f, 1e9f}; }
    else { area = nullptr; nothing = at; }
  } else if (file.there() && (area ? far(at) > MOVED : far(at - nothing) > 1500)) {
    const Spot middle = at + Spot{sinf(heading), cosf(heading)} * 200;
    const double la = lat + middle.y / Area::LAT_M, lo = lon + middle.x / (Area::LON_M * cos(lat * M_PI / 180));
    next = std::async(std::launch::async, [this, la, lo] { return file.around(la, lo, REACH); });
  }
}

// ===== the demo's town =====
void MapView::pretend(const Drive& d) {
  if (pretended < -1e8) { reset(); at = {}; heading = 0; along = d.along; pretended = d.along - 1e6; }
  for (; along + 1 <= d.along; along++) { heading += d.bend(along); at = at + Spot{sinf(heading), cosf(heading)}; }
  const auto walk = [&](float back, float ahead, const auto& f) {  // f(where on its road, the spot, the heading)
    Spot p = at; float h = heading;
    for (int i = 0; i > -(int)back; i--) { p = p - Spot{sinf(h), cosf(h)}; h -= d.bend(along + i); }
    for (int i = -(int)back; i < (int)ahead; i++) { f(along + i, p, h); h += d.bend(along + i + 1); p = p + Spot{sinf(h), cosf(h)}; }
  };
  route.clear();
  gone = (float)(d.along - along);
  walk(0, 700, [&](double s, Spot p, float) { if ((long)(s - along) % 6 == 0) route.push_back(p); });
  if (fabs(along - pretended) < MOVED) return;
  pretended = along;
  auto a = std::make_shared<Area>();
  struct Mark { Spot at; bool fast; };
  std::vector<Mark> marks; std::vector<Spot> mine;
  walk(500, 1300, [&](double s, Spot p, float) { if (const long i = lround(s); i % 6 == 0) { mine.push_back(p); if (i % 12 == 0) marks.push_back({p, d.highway(s)}); } });
  const auto mineFrom = [&](Spot p, bool& fast) { float best = 1e9f; for (const Mark& m : marks) if (const float n = far(m.at - p); n < best) { best = n; fast = m.fast; } return best; };
  static const char* const called[] = {"Oak St", "Elm St", "Mill Rd", "Park Ave", "Lake Rd", "Birch Ln", "Main St", "Pine St", "River Rd", "Hill St", "Cedar St", "Maple Ave", "First St"};
  const auto dice = [](int x, int y) { const uint32_t n = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u; return (int)((n ^ n >> 13) * 1274126177u >> 16) % 100; };
  const auto corner = [&](int x, int y) { return Spot{x * 104 + 16 * sinf(y * 1.3f), y * 128 + 14 * sinf(x * 1.1f)}; };  // streets every hundred metres, not quite straight
  const int cx = (int)lroundf(at.x / 104), cy = (int)lroundf(at.y / 128);
  for (int x = cx - 9; x <= cx + 9; x++) for (int y = cy - 7; y <= cy + 9; y++) for (int way = 0; way < 2; way++) {
    const Spot p = corner(x, y), q = way ? corner(x + 1, y) : corner(x, y + 1), e = q - p;
    bool fast = false, over = false; int near = 0;
    for (int k = 0; k < 8; k++) { const float m = mineFrom(p + e * ((k + 0.5f) / 8), fast); near += m < 30; over |= m < 12; }
    if (near > (over ? 5 : 1)) continue;  // it would run along the road you are on
    const int line = way ? y : x, all = dice(line, way);
    if (fast && (!way || line % 3)) continue;
    const int kind = line % 5 == 0 ? 2 : 1;
    a->roads.push_back({kind, false, called[all % std::size(called)], {p, q}});
    const int block = dice(x, y);
    if (!way && block < 12) { const Spot r = corner(x + 1, y), t = corner(x + 1, y + 1), m = (p + t) * 0.5f; std::vector<Spot> s; for (const Spot c : {p, q, t, r}) s.push_back(m + (c - m) * 0.88f); bool f; if (mineFrom(m, f) > 90) a->shapes.push_back({block < 4 ? Area::WATER : Area::PARK, s}); }
    if (fast) continue;
    const float n = far(e); const Spot u = e * (1 / n), v{u.y, -u.x};
    for (float s = 24; s < n - 18; s += 23) for (int k = -1; k <= 1; k += 2) {
      const int by = k > 0 ? (way ? dice(x, y - 1) : block) : (way ? block : dice(x - 1, y)), own = dice(x * 31 + (int)s, y * 17 + k + way * 5);
      const Spot h = p + u * s + v * (19.0f * k);
      bool f;
      if (by >= 12 && own > 12 && mineFrom(h, f) > 24) a->houses.push_back({h, u * (5.5f + own % 4), 4.2f + own % 3});
    }
  }
  a->roads.push_back({d.highway(along) ? 4 : 3, false, "", mine});
  area = a;
}

// ===== the picture =====
class Sheet {  // what will be drawn, in order, already where it goes on the strip
 public:
  Sheet(Spot at, float heading) : at(at), s(sinf(heading)), c(cosf(heading)) {}
  Spot turned(Spot p) const { const Spot d = p - at; return {d.x * s + d.y * c, d.x * c - d.y * s}; }  // ahead, to the right
  void shape(const std::vector<Spot>& p, Rgb k) {  // ahead and to the right; what is behind the camera is cut off
    begin();
    for (size_t i = 0; i < p.size(); i++) {
      const Spot a = p[i], b = p[(i + 1) % p.size()];
      if (a.x >= NEAREST) add(see(a.x, a.y));
      if ((a.x < NEAREST) != (b.x < NEAREST)) { const float u = (NEAREST - a.x) / (b.x - a.x); add(see(NEAREST, a.y + (b.y - a.y) * u)); }
    }
    end(k);
  }
  void four(Dot a, Dot b, Dot d, Dot e, Rgb k) { begin(); add(a); add(b); add(d); add(e); end(k); }
  // A road of some width; side: its middle that far to the right; longer: at both ends
  void ribbon(const std::vector<Spot>& p, float wide, Rgb k, float side = 0, float longer = 0, float alpha = 1) {
    way.clear();
    for (size_t i = 0; i < p.size(); i++) {
      if (i && far(p[i] - p[i - 1]) < 0.05f) continue;
      if (way.empty() && i && p[i - 1].x < NEAREST) way.push_back(cut(p[i - 1], p[i]));
      if (p[i].x >= NEAREST && p[i].x <= FARTHEST) way.push_back(p[i]);
      else if (!way.empty()) { if (p[i].x < NEAREST) way.push_back(cut(p[i], way.back())); else way.push_back(p[i]); piece(wide, k, side, longer, alpha); way.clear(); }
    }
    piece(wide, k, side, longer, alpha);
  }
  void paint(Canvas& c) const {
    for (const Item& i : items) if (i.x1 > c.x0 && i.x0 < c.x1) c.shape(&dots[i.from], i.n, i.k, i.alpha);
  }
 private:
  static Spot cut(Spot behind, Spot p) { const float u = p.x - behind.x > 1e-3f ? std::clamp((NEAREST - behind.x) / (p.x - behind.x), 0.0f, 1.0f) : 0; return behind + (p - behind) * u; }
  void piece(float wide, Rgb k, float side, float longer, float alpha) {
    if (way.size() < 2 || far(way[1] - way[0]) < 1e-3f) return;
    const size_t n = way.size();
    left.clear(); right.clear();
    for (size_t i = 0; i < n; i++) {
      Spot in = i ? way[i] - way[i - 1] : way[1] - way[0], out = i + 1 < n ? way[i + 1] - way[i] : in;
      in = in * (1 / std::max(1e-3f, far(in))); out = out * (1 / std::max(1e-3f, far(out)));
      Spot m = in + out;
      const float l = far(m);
      if (l < 0.3f) m = in; else m = m * (1 / l);
      const float grow = std::min(1.6f, 1 / std::max(0.2f, m.x * in.x + m.y * in.y));
      const Spot across{-m.y * grow, m.x * grow};  // to the right of the way
      Spot q = way[i] + across * side;
      if (!i) q = q - in * longer;
      if (i + 1 == n) q = q + in * longer;
      left.push_back(q - across * (wide / 2)); right.push_back(q + across * (wide / 2));
    }
    begin();
    for (const Spot& q : left) add(see(std::max(q.x, NEAREST - 10), q.y));
    for (size_t i = n; i--;) add(see(std::max(right[i].x, NEAREST - 10), right[i].y));
    end(k, alpha);
  }
  void begin() { from = dots.size(); }
  void add(Dot d) { dots.push_back({d.x, d.y}); }
  void end(Rgb k, float alpha = 1) {
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (size_t i = from; i < dots.size(); i++) { x0 = std::min(x0, dots[i][0]); x1 = std::max(x1, dots[i][0]); y0 = std::min(y0, dots[i][1]); y1 = std::max(y1, dots[i][1]); }
    if (dots.size() - from < 3 || y1 < 0 || y0 > 320 || x1 < 454 || x0 > 1480) { dots.resize(from); return; }
    items.push_back({from, (int)(dots.size() - from), k, alpha, (int)floorf(x0), (int)ceilf(x1)});
  }
  struct Item { size_t from; int n; Rgb k; float alpha; int x0, x1; };
  std::vector<std::array<float, 2>> dots;
  std::vector<Item> items;
  std::vector<Spot> way, left, right;
  size_t from = 0;
  Spot at;
  float s, c;
};

static std::vector<Spot> part(const std::vector<Spot>& p, float from, float to) {  // of a way, in metres along it
  std::vector<Spot> out;
  float s = 0;
  for (size_t i = 1; i < p.size() && s < to; i++) {
    const Spot d = p[i] - p[i - 1]; const float n = far(d);
    if (n < 1e-3f) continue;
    if (s + n > from) {
      if (out.empty()) out.push_back(p[i - 1] + d * (std::max(0.0f, from - s) / n));
      out.push_back(p[i - 1] + d * (std::min(n, to - s) / n));
    }
    s += n;
  }
  return out;
}

void MapView::labels(const std::vector<Box>& taken, const std::string& mine, float dt) {
  const Sheet eye(at + off, heading);
  const auto box = [&](const std::string& s, Spot p, Box& b) {
    const Spot q = eye.turned(p);
    if (q.x < -40 || q.x > 420) return false;
    const Dot o = see(q.x, q.y);
    const float w = Canvas::width(s.c_str(), 16) + 18;
    b = {roundf(o.x - w / 2), roundf(o.y - 13), w, 26, 8};
    return b.x > 466 && b.x + w < 1464 && b.y > 6 && b.y + 26 < 296;
  };
  const auto hits = [](const Box& a, const Box& b, float room) { return a.x < b.x + b.w + room && b.x < a.x + a.w + room && a.y < b.y + b.h + room && b.y < a.y + a.h + room; };
  std::vector<Box> all = taken;
  Box b;
  for (Label& l : names) {
    l.stays = l.stays && area && l.name != mine && box(l.name, l.at, b) && std::none_of(all.begin(), all.end(), [&](const Box& o) { return hits(o, b, 2); });
    if (l.stays) all.push_back(b);
    l.seen = std::clamp(l.seen + (l.stays ? dt : -dt) / 0.25f, 0.0f, 1.0f);
  }
  std::erase_if(names, [](const Label& l) { return !l.stays && l.seen <= 0; });
  if ((look -= dt) > 0 || !area) return;
  look = 0.2f;
  for (int round = 0; round < 2 && names.size() < 7; round++) {
    float best = 1e9f; Label found; Box where;
    for (const auto& r : area->roads) {
      if (r.name.empty() || r.name == mine || r.ramp || std::any_of(names.begin(), names.end(), [&](const Label& l) { return l.name == r.name; })) continue;
      for (size_t i = 0; i + 1 < r.at.size(); i++) {
        const Spot d = r.at[i + 1] - r.at[i]; const int n = (int)(far(d) / 30) + 1;
        for (int k = 0; k < n; k++) {
          const Spot p = r.at[i] + d * ((k + 0.5f) / n);
          if (far(p - at) > 450 || !box(r.name, p, b)) continue;
          const float x = b.x + b.w / 2, y = b.y + 13, cost = fabsf(fabsf(x - CX) - 190) * 0.5f + fabsf(y - 120) - r.kind * 60;  // to one side of the road, not too far off
          if (cost < best && std::none_of(all.begin(), all.end(), [&](const Box& o) { return hits(o, b, 14); })) { best = cost; found = {r.name, p}; where = b; }
        }
      }
    }
    if (best > 1e8f) return;
    names.push_back(found); all.push_back(where);
  }
}

void MapView::draw(Canvas& c, const Drive& d, int x0, float cardsFrom) {
  const float n = d.night;
  const auto tone = [&](Rgb Look::* k) { return mix(DAY.*k, NIGHT.*k, n); };
  const Rgb land = tone(&Look::land), road = tone(&Look::road), edge = tone(&Look::edge), roof = tone(&Look::roof), wall = tone(&Look::wall), line = tone(&Look::line);
  const Rgb amber = mix({255, 150, 20}, AMBER, n), mine = mix(WHITE, MINE_NIGHT, n);
  Sheet sheet(at + off, heading);
  std::vector<Spot> p;
  const auto turned = [&](const std::vector<Spot>& w) -> const std::vector<Spot>& { p.clear(); for (const Spot& s : w) p.push_back(sheet.turned(s)); return p; };
  // the way ahead, from the truck on; it starts where the truck is drawn, also while that is still a bit off
  std::vector<Spot> way;
  for (const Spot& s : part(route, gone, 1200)) way.push_back(sheet.turned(s + off * std::max(0.0f, 1 - far(s - at) / 60)));

  if (area) {
    for (const int kind : {(int)Area::PARK, (int)Area::WATER, (int)Area::LAND})
      for (const auto& s : area->shapes) if (s.kind == kind) sheet.shape(turned(s.at), kind == Area::PARK ? tone(&Look::park) : kind == Area::WATER ? tone(&Look::water) : land);
    for (const auto& s : area->streams) sheet.ribbon(turned(s.at), s.wide, tone(&Look::water));
    for (const auto& r : area->roads) if (r.kind) sheet.ribbon(turned(r.at), WIDE[r.kind] + 3.5f, edge, 0, 2);
    for (int kind = 0; kind < 5; kind++) for (const auto& r : area->roads) if (r.kind == kind) sheet.ribbon(turned(r.at), WIDE[kind], kind ? road : mix(land, road, 0.55f), 0, 2);
    // houses, the farthest first
    struct Seen { float a; Spot at, along; float half; };
    std::vector<Seen> seen;
    for (const auto& h : area->houses) {
      const Spot q = sheet.turned(h.at);
      if (q.x < -78 || q.x > 520 || fabsf(q.y) > 300 + (q.x + 80) * 0.95f) continue;
      const Spot e = sheet.turned(h.at + h.along) - q;
      seen.push_back({q.x, q, e, h.half});
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.a > b.a; });
    const auto block = [&](const Spot* q, size_t count, float tall) {  // its walls that face us, and the roof
      for (size_t i = 0; i < count; i++) {
        const Spot a = q[i], b = q[(i + 1) % count];
        if (((b.y - a.y) * (-BACK - a.x) - (b.x - a.x) * (0 - a.y)) > 0 || a.x < NEAREST || b.x < NEAREST) continue;
        sheet.four(see(a.x, a.y), see(b.x, b.y), see(b.x, b.y, tall), see(a.x, a.y, tall), wall);
      }
    };
    for (const Seen& s : seen) {
      const float l = std::max(0.1f, far(s.along));
      const Spot w = Spot{-s.along.y, s.along.x} * (s.half / l), q[4] = {s.at + s.along + w, s.at + s.along - w, s.at - s.along - w, s.at - s.along + w};  // clockwise from above
      if (s.a < 330) block(q, 4, 5.5f);
      sheet.four(see(q[0].x, q[0].y, 5.5f), see(q[1].x, q[1].y, 5.5f), see(q[2].x, q[2].y, 5.5f), see(q[3].x, q[3].y, 5.5f), roof);
    }
    for (const auto& s : area->shapes) if (s.kind == Area::BUILDING) {
      const auto& q = turned(s.at);
      if (std::any_of(q.begin(), q.end(), [](Spot t) { return t.x < -70; }) || std::all_of(q.begin(), q.end(), [](Spot t) { return t.x > 520; })) { if (q[0].x < 520) sheet.shape(q, wall); continue; }
      sheet.shape(q, wall);  // its shadow side; the roof stands above it
      std::vector<Spot> up;
      for (const Spot& t : q) { const float k = (UP - 9) / UP; up.push_back({(t.x + BACK) / k - BACK, t.y / k}); }  // the spot on the ground behind it
      for (size_t i = 0; i < q.size(); i++) { const size_t j = (i + 1) % q.size(); sheet.four(see(q[i].x, q[i].y), see(q[j].x, q[j].y), see(up[j].x, up[j].y), see(up[i].x, up[i].y), wall); }
      sheet.shape(up, roof);
    }
  }
  // your road, behind and ahead, and the line on it
  std::vector<Spot> own;
  for (const Spot& s : trail) { const Spot q = sheet.turned(s); if (q.x < -3) own.push_back(q); }
  if (own.empty()) own.push_back({-90, 0});
  own.push_back({0, 0});
  for (const Spot& s : way) if (s.x > 2 || own.size() > 40) own.push_back(s);
  if (own.size() < 3 && !area) own.push_back({700, 0});
  if (!way.empty() || !area) { sheet.ribbon(own, 20, edge); sheet.ribbon(own, 15, mine); }
  const float lane = d.oneWay || !placed ? 0 : 3;
  const float lead = d.lead > 0 && !way.empty() ? 28 + d.lead : 0;  // a bit farther than it is, to leave room for the line
  const bool curve = !way.empty() && ((d.bendMph && d.mph > d.bendMph + 2) || (d.why == Drive::CURVE && std::isfinite(d.curveIn)));
  const float curveAt = d.why == Drive::CURVE && !d.bendMph ? d.curveIn * d.mph * 0.44704f : d.bendIn;
  if (!way.empty() && d.numbers()) {
    const Rgb now = d.why == Drive::CAR ? amber : line;
    if (lead) { sheet.ribbon(part(way, lead, 900), 3.2f, line, lane, 0, 0.6f); sheet.ribbon(part(way, 0, lead), 6.4f, now, lane); }
    else sheet.ribbon(part(way, 0, 900), 6.4f, line, lane);
    if (curve) sheet.ribbon(part(way, curveAt, curveAt + 90), 7.4f, amber, lane);
  }

  team().run(x0, c.w, [&](int a, int b) {
    Canvas part = c;
    part.x0 = a; part.x1 = b;
    part.fill(a, b, land);
    sheet.paint(part);
    const uint32_t far_ = pack(land);  // it fades into the distance
    for (int x = a; x < b; x++) { uint32_t* q = part.column(x); for (int y = 0; y < 70; y++) { const float k = 1 - y / 70.0f; q[y] = over(q[y], far_, (uint32_t)(150 * k * sqrtf(k))); } }
  });

  // what stands on it
  const int was = c.x0;
  c.x0 = x0;
  std::vector<Box> taken = {{454, 0, 520, 62}, {454, 144, 218, 176}, {1226, 144, 254, 176}, {936, 130, 66, 190}};  // the cards, and the truck's own road
  if (cardsFrom < 1470) taken.push_back({cardsFrom, 0, 1480 - cardsFrom, 140});
  const auto spot = [&](float s) { const auto q = part(way, std::max(0.0f, s - 1), s + 1); if (q.size() < 2) return Dot{-1, -1}; const Spot e = q.back() - q[0]; const float l = std::max(0.01f, far(e)); return see(q[0].x - e.y / l * lane, q[0].y + e.x / l * lane); };
  const float lit[3] = {1 - 0.1f * n, 1 - 0.1f * n, 1 - 0.08f * n};
  char a[24], b[24];
  const auto chip = [&](float x, float y, Rgb k) {
    const float w = std::max(Canvas::width(a, 24), Canvas::width(b, 16, false)) + 24;
    x = roundf(std::clamp(x, 690 + w / 2, 1216 - w / 2)); y = roundf(std::clamp(y, 32.0f, 270.0f));
    c.box(x - w / 2, y - 27, w, 54, 10, {8, 11, 16}); c.text(x, y - 9, a, 24, k); c.text(x, y + 14, b, 16, SOFT, false);
    taken.push_back({x - w / 2, y - 27, w, 54});
  };
  const auto pin = [&](Dot q, float to) { c.line(q.x, q.y, to, q.y, 2, mix({30, 36, 44}, WHITE, n)); c.dot(q.x, q.y, 6, BLACK); c.dot(q.x, q.y, 4.5f, WHITE); };
  const auto free_ = [](Dot q) { return q.y > 100 || q.x > 1000; };  // not under what is at the top left
  if (d.numbers() && curve && curveAt > 12) if (const Dot q = spot(curveAt + 30); free_(q) && q.y > 12 && q.y < 250 && q.x > 700 && q.x < 1210) {
    const bool right = d.bendMph ? d.bendRight : d.bends > 0;
    if (d.bendMph) snprintf(a, sizeof a, "%d mph", d.bendMph); else snprintf(a, sizeof a, "Curve");
    snprintf(b, sizeof b, "%.0f ft", roundf(curveAt * 3.28084f / 50) * 50);
    const float to = q.x + (right ? -100 : 100);
    pin(q, to); chip(to, q.y, AMBER);
  }
  if (d.numbers() && d.nextLimit && d.nextLimitIn > 10) if (const Dot q = spot(d.nextLimitIn); free_(q) && q.y > 6 && q.y < 240 && q.x > 700 && q.x < 1150) {
    const float x = roundf(q.x + 60), y = roundf(std::max(q.y, 34.0f));
    pin({q.x, y}, x);
    c.box(x - 25, y - 31, 50, 62, 6, WHITE); c.box(x - 22.5f, y - 28.5f, 45, 57, 4, WHITE, 1, 1.6f, BLACK);
    snprintf(a, sizeof a, "%d", d.nextLimit); snprintf(b, sizeof b, "%.0f ft", roundf(d.nextLimitIn * 3.28084f / 50) * 50);
    c.text(x, y - 20, "SPEED", 10, BLACK); c.text(x, y - 10, "LIMIT", 10, BLACK); c.text(x, y + 12, a, 31, BLACK);
    const float w = Canvas::width(b, 18) + 16;
    c.box(x + 30, y - 14, w, 28, 7, {8, 11, 16}); c.text(x + 30 + w / 2, y, b, 18, WHITE);
    taken.push_back({x - 25, y - 31, 60 + w, 62});
  }
  if (lead) if (const Dot q = spot(lead); q.y > -10 && q.x > 0) {
    const Picture& car = picture("map_car");
    const float w = (float)car.w() / 2, h = (float)car.h() / 2, k = std::clamp(1.05f - lead / 900, 0.6f, 1.0f);
    c.sprite(car, q.x - w * k / 2, q.y - h * k * 0.66f, w * k, h * k, lit);  // its back is where the line ends
    snprintf(a, sizeof a, "%.0f ft", d.lead < 60 ? roundf(d.lead * 3.28084f / 5) * 5 : roundf(d.lead * 3.28084f / 10) * 10);
    if (d.leadSeconds > 0 && d.mph > 5) snprintf(b, sizeof b, "%.1f sec", d.leadSeconds); else snprintf(b, sizeof b, "ahead");
    chip(q.x + 82, q.y - 14, d.why == Drive::CAR ? AMBER : ACCENT);
  }
  labels(taken, d.street, step_);
  for (const Label& l : names) {
    const Spot q = sheet.turned(l.at); const Dot o = see(q.x, q.y);
    const float w = Canvas::width(l.name.c_str(), 16) + 18, x = roundf(o.x), y = roundf(o.y);
    c.box(roundf(x - w / 2), y - 13, w, 26, 8, tone(&Look::label), l.seen, 1.4f, tone(&Look::rim)); c.text(x, y, l.name.c_str(), 16, tone(&Look::words), true, MIDDLE, l.seen);
  }
  const Picture& truck = picture("map_truck");
  const Dot me = see(0, lane);
  c.sprite(truck, me.x - truck.w() / 4.0f, me.y - 14, truck.w() / 2.0f, truck.h() / 2.0f, lit);
  if (d.braking) for (int s = -1; s <= 1; s += 2) c.glow(me.x + s * 15, me.y + 66, 13, {255, 40, 30}, 1);
  if (!area && d.mode != Drive::DEMO) {
    const char* const s = !file.there() ? "There's no map on the card yet"
                        : !placed ? (d.nativeOnly ? "Map needs the optional comma add-on" : "The comma doesn't say where you are")
                        : next.valid() ? "Reading the map" : "No map for this area";
    const float w = Canvas::width(s, 19) + 30;
    c.box(CX - w / 2, 70, w, 36, 10, {8, 11, 16}, 0.9f); c.text(CX, 88, s, 19, SOFT);
  }
  c.x0 = was;
}
