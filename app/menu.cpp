#include "menu.h"

#include <algorithm>
#include <cstdio>

bool Menu::read(const Json& m) {
  if (m["ver"].kind != Json::TEXT || m["items"].kind != Json::LIST || m["sections"].kind != Json::LIST) return false;
  items.clear(); sections.clear(); heard = false;
  ver = m["ver"].text;
  for (const Json& j : m["items"].list) {
    Item i;
    i.key = j["key"].text; i.name = j["name"].text; i.about = j["about"].text; i.unit = j["unit"].text;
    const std::string& kind = j["kind"].text;
    i.kind = kind == "choice" ? Item::CHOICE : kind == "number" ? Item::NUMBER : Item::TOGGLE;
    for (const Json& o : j["options"].list) i.options.push_back(o.text);
    if (i.kind == Item::NUMBER) {
      i.lo = j["min"].value(0); i.hi = j["max"].value(0); i.step = j["step"].value(1);
      if (!(i.step > 0)) i.step = 1;
      for (float s = i.step; i.places < 3 && fabsf(s - roundf(s)) > 1e-3f; s *= 10) i.places++;
    }
    i.restarts = j["restarts"].yes();
    items.push_back(std::move(i));
  }
  for (const Json& s : m["sections"].list) {
    Section out{s["name"].text, {}};
    for (const Json& g : s["groups"].list) {
      Group group{g["name"].text, {}};
      for (const Json& n : g["items"].list) if (const float at = n.value(-1); at >= 0 && at < (float)items.size()) group.items.push_back((int)at);
      out.groups.push_back(std::move(group));
    }
    sections.push_back(std::move(out));
  }
  return true;
}

void Menu::hear(const Json& v) {
  if (v["ver"].text != ver || ver.empty() || v["values"].size() != items.size()) return;
  for (size_t n = 0; n < items.size(); n++) {
    const Json &one = v["values"].at(n), &is = one.at(0);
    items[n].value = is.kind == Json::BOOL ? is.yes() : is.value();
    items[n].why = one.at(1).text;
    items[n].locks.clear();
  }
  for (const auto& [why, which] : v["locks"].fields)
    for (const Json& n : which.list) if (const float at = n.value(-1); at >= 0 && at < (float)items.size()) items[(size_t)at].locks = why;
  heard = true;
}

void Menu::lost() {
  if (!asked.empty()) note = "Lost the comma: check if that setting changed";
  asked.clear(); waiting = 0; heard = false;
  for (Item& i : items) { i.value = NAN; i.why.clear(); i.locks.clear(); }
}

const Menu::Item* Menu::find(const char* key) const {
  const Item* any = nullptr;
  for (const Item& i : items) if (i.key == key) { if (i.shown()) return &i; any = &i; }
  return any;
}

float Menu::value(const Item& i) const {
  for (auto c = asked.rbegin(); c != asked.rend(); c++) if (c->key == i.key) return c->value;
  return i.value;
}

std::string Menu::says(const Item& i, float v) const {
  if (std::isnan(v)) return "\u2013";
  if (i.kind == Item::TOGGLE) return v != 0 ? "On" : "Off";
  if (i.kind == Item::CHOICE) return v >= 0 && v < (float)i.options.size() ? i.options[(size_t)v] : "Something else";
  char t[24]; snprintf(t, sizeof t, "%.*f", i.places, v == 0 ? 0 : v);
  return i.unit.empty() ? t : t + std::string(i.unit == "%" ? "" : " ") + i.unit;
}

bool Menu::busy(const std::string& key) const { return std::any_of(asked.begin(), asked.end(), [&](const Change& c) { return c.key == key; }); }

void Menu::change(const std::vector<Change>& all) {
  for (const Change& c : all) {
    // a newer wish for the same setting replaces one that hasn't left yet
    for (size_t n = waiting ? 1 : 0; n < asked.size();) if (asked[n].key == c.key) asked.erase(asked.begin() + (long)n); else n++;
    asked.push_back(c);
  }
}

int Menu::due(std::string& f) {
  while (!waiting && !asked.empty()) {
    const Change& c = asked.front();
    const Item* i = find(c.key.c_str());
    if (!i) { asked.clear(); note = "The comma doesn't have that setting"; return 0; }
    if (i->shown() && i->value == c.value) { asked.pop_front(); continue; }  // it is that already
    char t[32];
    if (i->kind == Item::TOGGLE) snprintf(t, sizeof t, c.value != 0 ? "true" : "false"); else snprintf(t, sizeof t, "%.*f", i->kind == Item::NUMBER ? i->places : 0, c.value);
    f = "\"ver\":\"" + ver + "\",\"key\":\"" + c.key + "\",\"value\":" + t;
    return waiting = ++last;
  }
  return 0;
}

void Menu::answered(int id, int code, const Json& body) {
  if (!waiting || id != waiting) return;
  waiting = 0;
  if (code == 200) { asked.pop_front(); hear(body); return; }
  asked.clear();
  const std::string& said = body["error"].text;
  note = code == 403 ? "The comma didn't take the PIN" : code == 429 ? "Too many wrong PINs: wait a minute" : code == 409 && !said.empty() ? said
       : code ? "The comma couldn't change that" : "The comma didn't answer: check that setting";
}
