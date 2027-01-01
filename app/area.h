// What is around the truck: roads, houses, parks and water, read from the map on Tina's own card (map/pack.cpp made it).
#pragma once
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct Spot { float x = 0, y = 0; };  // metres, east and north
inline Spot operator+(Spot a, Spot b) { return {a.x + b.x, a.y + b.y}; }
inline Spot operator-(Spot a, Spot b) { return {a.x - b.x, a.y - b.y}; }
inline Spot operator*(Spot a, float k) { return {a.x * k, a.y * k}; }
inline float far(Spot a) { return sqrtf(a.x * a.x + a.y * a.y); }

struct Area {  // everything is measured from its origin
  static constexpr double LAT_M = 110540, LON_M = 111320;  // metres in a degree; the second times cos(latitude), as on the comma
  double lat = 0, lon = 0;
  Spot spot(double la, double lo) const { return {(float)((lo - lon) * LON_M * cos(lat * M_PI / 180)), (float)((la - lat) * LAT_M)}; }
  enum { PARK = 1, WATER, BUILDING, LAND };
  struct Road { int kind = 0; bool ramp = false; std::string name; std::vector<Spot> at; };  // kind: 0 a service road to 4 a highway
  struct Shape { int kind = 0; std::vector<Spot> at; };
  struct Stream { float wide = 0; std::vector<Spot> at; };
  struct House { Spot at, along; float half = 0; };  // along: from its middle to one end; half: as wide to each side
  std::vector<Road> roads;
  std::vector<Shape> shapes;
  std::vector<Stream> streams;
  std::vector<House> houses;
};

class MapFile {
 public:
  ~MapFile();
  bool open(const std::string& path);
  bool there() const { return data; }
  std::shared_ptr<const Area> around(double lat, double lon, float reach) const;  // null: nothing is known there
 private:
  void square(uint32_t key, Area& a) const;
  const uint8_t* data = nullptr;
  size_t size = 0;
  uint32_t squares = 0, names = 0;
};
