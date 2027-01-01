#include "area.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>

static const double STEP = 5e-6;  // degrees; 2000 of them in a square

template <class T> static T get(const uint8_t* p) { T v; memcpy(&v, p, sizeof v); return v; }

MapFile::~MapFile() { if (data) munmap((void*)data, size); }

bool MapFile::open(const std::string& path) {
  const int f = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (f < 0) return false;
  struct stat s;
  void* p = MAP_FAILED;
  if (!fstat(f, &s) && s.st_size > 16) p = mmap(nullptr, (size_t)s.st_size, PROT_READ, MAP_PRIVATE, f, 0);
  ::close(f);
  if (p == MAP_FAILED) return false;
  const uint8_t* d = (const uint8_t*)p;
  const size_t all = (size_t)s.st_size;
  const uint32_t n = get<uint32_t>(d + 8), text = get<uint32_t>(d + 12);
  if (memcmp(d, "TINAMAP1", 8) || 16 + (uint64_t)n * 12 + text > all) { munmap(p, all); return false; }
  if (data) munmap((void*)data, size);
  data = d; size = all; squares = n; names = text;
  return true;
}

// I-75 and not its full name; and short, as on a sign.
static std::string called(std::string name, std::string ref) {
  ref = ref.substr(0, ref.find(';'));
  if (ref.size() > 2 && ref[0] == 'I' && (ref[1] == ' ' || ref[1] == '-') && isdigit((unsigned char)ref[2])) { ref[1] = '-'; return ref; }
  static const char* const ends[][2] = {{" Street", " St"}, {" Avenue", " Ave"}, {" Road", " Rd"}, {" Highway", " Hwy"}, {" Boulevard", " Blvd"}, {" Drive", " Dr"}, {" Lane", " Ln"}, {" Court", " Ct"}, {" Parkway", " Pkwy"}, {" Circle", " Cir"}, {" Place", " Pl"}};
  for (const auto& e : ends) if (const size_t n = strlen(e[0]); name.size() > n && !name.compare(name.size() - n, n, e[0])) { name.replace(name.size() - n, n, e[1]); break; }
  static const char* const starts[][2] = {{"East ", "E "}, {"West ", "W "}, {"North ", "N "}, {"South ", "S "}};
  for (const auto& b : starts) if (const size_t n = strlen(b[0]); !name.compare(0, n, b[0]) && name.find(' ', n) != std::string::npos) { name.replace(0, n, b[1]); break; }
  return name.empty() ? ref : name;
}

void MapFile::square(uint32_t key, Area& a) const {
  const uint8_t* const index = data + 16;
  uint32_t lo = 0, hi = squares;
  while (lo < hi) { const uint32_t mid = (lo + hi) / 2; if (get<uint32_t>(index + (size_t)mid * 12) < key) lo = mid + 1; else hi = mid; }
  if (lo == squares || get<uint32_t>(index + (size_t)lo * 12) != key) return;
  const uint64_t from = get<uint32_t>(index + (size_t)lo * 12 + 4), bytes = get<uint32_t>(index + (size_t)lo * 12 + 8);
  if (from + bytes > size) return;
  const uint8_t *p = data + from, *const end = p + bytes, *const text = index + (size_t)squares * 12;
  const Spot corner = a.spot(((int)(key / 36000) - 18000) * 0.01, ((int)(key % 36000) - 18000) * 0.01);
  const Spot step = {(float)(STEP * Area::LON_M * cos(a.lat * M_PI / 180)), (float)(STEP * Area::LAT_M)};
  const auto left = [&](size_t n) { return (size_t)(end - p) >= n; };
  const auto count = [&] { if (!left(2)) { p = end; return 0; } const int n = get<uint16_t>(p); p += 2; return n; };
  const auto spot = [&] { const Spot s = {corner.x + get<int16_t>(p) * step.x, corner.y + get<int16_t>(p + 2) * step.y}; p += 4; return s; };
  const auto points = [&](std::vector<Spot>& out) {
    const int n = count();
    if (!left((size_t)n * 4)) { p = end; return false; }
    out.reserve((size_t)n);
    for (int i = 0; i < n; i++) out.push_back(spot());
    return n > 1;
  };
  for (int n = count(); n > 0 && left(7); n--) {
    Area::Road r;
    r.kind = std::min(p[0] & 7, 4); r.ramp = p[0] & 16;
    const uint32_t name = get<uint32_t>(p + 1); p += 5;
    if (name < names && name + 1 + text[name] <= names) {
      const std::string both((const char*)text + name + 1, text[name]); const size_t cut = both.find('\x1f');
      if (cut != std::string::npos) r.name = called(both.substr(0, cut), both.substr(cut + 1));
    }
    if (points(r.at)) a.roads.push_back(std::move(r));
  }
  for (int n = count(); n > 0 && left(3); n--) { Area::Shape s; s.kind = *p++; if (points(s.at) && s.at.size() > 2) a.shapes.push_back(std::move(s)); }
  for (int n = count(); n > 0 && left(3); n--) { Area::Stream s; s.wide = *p++; if (points(s.at)) a.streams.push_back(std::move(s)); }
  for (int n = count(); n > 0 && left(7); n--) {
    Area::House h;
    h.at = spot();
    const float half = p[0] / 4.0f, turn = p[2] * (float)M_PI / 256;
    h.along = {cosf(turn) * half, sinf(turn) * half}; h.half = p[1] / 4.0f; p += 3;
    a.houses.push_back(h);
  }
}

std::shared_ptr<const Area> MapFile::around(double lat, double lon, float reach) const {
  if (!data || !(fabs(lat) < 85) || !(fabs(lon) < 179)) return nullptr;
  auto a = std::make_shared<Area>();
  a->lat = lat; a->lon = lon;
  const double dy = reach / Area::LAT_M, dx = reach / (Area::LON_M * cos(lat * M_PI / 180));
  for (int y = (int)floor((lat - dy) * 100); y <= (int)floor((lat + dy) * 100); y++)
    for (int x = (int)floor((lon - dx) * 100); x <= (int)floor((lon + dx) * 100); x++) square((uint32_t)((y + 18000) * 36000 + x + 18000), *a);
  if (a->roads.empty()) return nullptr;
  std::erase_if(a->houses, [&](const Area::House& h) { return far(h.at) > reach; });
  return a;
}
