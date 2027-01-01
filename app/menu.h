// The comma's own settings: what there is, what each one is now, and the changes on their way to it.
// The comma's server makes the list and keeps the rules; nothing about a setting is decided here.
#pragma once
#include <cmath>
#include <deque>
#include <string>
#include <vector>

#include "json.h"

class Menu {
 public:
  struct Item {
    std::string key, name, about, why, locks;  // why: it can't be changed now; locks: what it will say when openpilot drives
    enum Kind { TOGGLE, CHOICE, NUMBER } kind = TOGGLE;
    std::vector<std::string> options;
    std::string unit;
    float lo = 0, hi = 1, step = 1;
    int places = 0;           // behind the point
    bool restarts = false;    // openpilot restarts for it
    float value = NAN;        // 0 or 1, the option, or the number; NAN: the comma doesn't show it for this truck
    bool shown() const { return !std::isnan(value); }
  };
  struct Group { std::string name; std::vector<int> items; };
  struct Section { std::string name; std::vector<Group> groups; };
  std::vector<Item> items;
  std::vector<Section> sections;

  bool read(const Json& menu);       // false: not a menu
  void hear(const Json& values);     // ignored when they are for another menu
  void lost();                       // the comma went away: nothing is known any more
  const Item* find(const char* key) const;       // the one that is shown, when it is on two pages
  float value(const Item& i) const;  // with what was just asked for
  float value(const char* key) const { const Item* i = find(key); return i ? value(*i) : NAN; }
  std::string says(const Item& i, float v) const;
  bool known() const { return heard; }
  const std::string& version() const { return ver; }

  struct Change { std::string key; float value; };
  void change(const std::vector<Change>& all);   // one after the other; when one is refused, the rest is dropped
  bool busy(const std::string& key) const;
  int due(std::string& fields);      // the next one to send, as JSON fields, and its number; or 0
  void answered(int id, int code, const Json& body);
  std::string note;                  // something to tell; whoever shows it takes it away
 private:
  std::deque<Change> asked;
  std::string ver;
  bool heard = false;
  int waiting = 0, last = 0;
};
