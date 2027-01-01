// The map from above and behind, with the truck on it, and what is ahead: the car, the curve, the next speed limit.
#pragma once
#include <future>
#include <memory>
#include <string>
#include <vector>

#include "area.h"
#include "canvas.h"
#include "drive.h"

class MapView {
 public:
  bool open(const std::string& path) { return file.open(path); }  // before the first step
  void step(const Drive& d, float dt);
  void draw(Canvas& c, const Drive& d, int x0, float cardsFrom);  // from column x0 to the right edge; cardsFrom: where a message at the top right begins
  bool known() const { return area != nullptr; }   // there is a map for where the truck is
  bool hasFile() const { return file.there(); }
 private:
  struct Label { std::string name; Spot at; float seen = 0; bool stays = true; };
  void hear(const Drive& d);
  void pretend(const Drive& d);                    // a town for the demo
  void reset();
  void move(Spot by);                              // the origin changed
  Spot onRoute(float s, float* turn = nullptr) const;  // turn: which way it goes there, radians from north
  void labels(const std::vector<Box>& taken, const std::string& mine, float dt);
  MapFile file;
  std::shared_ptr<const Area> area;
  std::future<std::shared_ptr<const Area>> next;   // being read
  double lat = 0, lon = 0;                         // the origin
  bool placed = false;                             // the comma said where the truck is
  int heard = 0;
  Spot at, off;                                    // the truck; and how far it is drawn from where it should be, until that wears off
  float heading = 0;                               // radians from north, to the right
  std::vector<Spot> route, trail;                  // the road ahead, from the truck on; and where it was
  float gone = 0;                                  // metres along the route since it was new
  Spot nothing = {1e9f, 1e9f};                     // here the map had nothing
  double pretended = -1e9, along = 0;              // the demo: where its town was made
  std::vector<Label> names;
  float look = 0, step_ = 0;
};
