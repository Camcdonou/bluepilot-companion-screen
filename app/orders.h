// What the keys ask of A-ICBM: gathered, sent once, and shown as asked until A-ICBM says yes or no.
// Nothing is ever sent twice or late: a tap that didn't get through is over.
#pragma once
#include <optional>
#include <string>

#include "drive.h"
#include "json.h"

class Orders {
 public:
  enum What { OFFSET, SPEED, AUTO, PAUSE, KINDS };
  // Plus and minus wait until the tapping stops, and then go as one. now: for a key that says it all in one tap.
  // Pausing goes before everything.
  void ask(What what, int value, bool now = false);
  // A-ICBM can have an amount over the limit for streets and one for highways. Then it takes no other, and
  // plus and minus change the setting for the road you are on. key: that setting, or empty.
  void road(const std::string& key, const std::string& menuVersion) { roadKey = key; ver = menuVersion; }
  int due(std::string& fields, bool& setting);  // something to send now, as JSON fields, and its number; or 0. setting: to the settings
  void answered(int id, int code, const Json& body);  // by the comma's server: 202 and a number to look for
  void hear(const Json& answer);               // A-ICBM's yes or no, in what the comma keeps telling
  void show(Drive& d) const;                   // what was asked, over what is
  void step(float dt, bool live);
  bool busy() const;
  std::string note;                            // something to tell; whoever shows it takes it away
 private:
  using Set = std::optional<int>[KINDS];
  static bool any(const Set& s) { for (const auto& v : s) if (v) return true; return false; }
  static void clear(Set& s) { for (auto& v : s) v.reset(); }
  void fail(const std::string& why) { clear(sent); note = why; }
  std::string roadKey, ver;
  bool viaRoad = false;  // what was sent is such a setting
  Set want, sent;
  float clock = 0, sendAt = 0, giveUp = 0;
  double seq = 0;  // of what was sent; 0: the comma hasn't answered yet
  int last = 0;
};

// Keeps to the preset that was picked: when the limit changes, so does what the preset stands for, and that is
// asked for. An amount set by hand is no preset and stays as it is.
class Preset {
 public:
  static constexpr int NOT_YET = -2, BY_HAND = -1;
  void tapped(const Drive& d) { asked = true; amount = d.offset; slot = d.preset; }
  // kept: which one it is, for the settings file. roads: A-ICBM changes the amount itself, for streets and highways.
  // may: it would take one now. True when d.offset is a new amount to ask for.
  bool step(Drive& d, float dt, bool busy, bool roads, bool may, int& kept);
 private:
  static constexpr int UNSEEN = -99;
  bool asked = false;
  int amount = 0, slot = BY_HAND;    // what was asked for, and as which preset
  int held = UNSEEN;                 // the amount when we last looked
  int zone = -1, tries = 0;
  float zoneFor = 0, wait = 0;
};
