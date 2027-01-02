// The real drive: turns the comma's answers into what the screen shows. What the comma doesn't send stays unknown.
#include <algorithm>

#include "drive.h"

static const float MS = 0.44704f;  // metres a second in a mile an hour

static Drive::Line lineOf(const Json& points, float sure) {
  Drive::Line l;
  l.sure = sure;
  for (const Json& p : points.list) {
    const float x = p.at(0).value(), y = p.at(1).value();
    if (std::isfinite(x) && std::isfinite(y) && x >= 0 && x < 400 && fabsf(y) < 200 && (l.at.empty() || x > l.at.back().first)) l.at.push_back({x, -y});  // the comma counts to the right
  }
  return l;
}

void Drive::hearTruck(const Json& t) {
  const auto fahrenheit = [&](const char* key) { return t[key].value() * 1.8f + 32; };
  Truck n;
  n.rpm = t["rpm"].value(); n.wheelKw = t["wheel_kw"].value(); n.gas = t["fuel_pct"].value();
  n.outside = fahrenheit("outside_c"); n.inside = fahrenheit("cabin_c"); n.engine = fahrenheit("coolant_c");
  n.battery = t["hv_soc_pct"].value();
  static const char* const at[4] = {"lf", "rf", "lr", "rr"};
  for (int i = 0; i < 4; i++) n.tire[i] = t["tires_kpa"][at[i]].value() / 6.895f;
  n.faster = t["accel"].value() / 9.81f; n.left = t["accel_left"].value() / 9.81f;
  n.pedal = t["pedal_pct"].value(); n.brake = t["brake_nm"].value();
  n.braking = t["brake_pedal"].kind == Json::BOOL ? t["brake_pedal"].yes() : -1;
  n.rear = t["awd_nm"].value(); n.odometer = t["odo_km"].value();
  n.mode = t["mode"].text.substr(0, 12);
  if (t["clock"].size() == 2) { n.hour = std::clamp((int)t["clock"].at(0).value(0), 0, 23); n.minute = std::clamp((int)t["clock"].at(1).value(0), 0, 59); }
  n.doors = t["open"].kind == Json::LIST;
  for (const Json& o : t["open"].list) n.open.push_back(o.text);
  // Grip: in a tight turn every wheel has its own speed, so there it keeps to what it was.
  const Json& w = t["wheels"];
  n.grip = said.grip;
  if (w.size() != 4 || heard < 3) n.grip = -1;
  else if (fabsf(steer) < 90) {
    const float a = w.at(0).value(0), b = w.at(1).value(0), c = w.at(2).value(0), d = w.at(3).value(0);
    const float least = std::min({a, b, c, d}), most = std::max({a, b, c, d});
    if (most - least > 3 && most > least * 1.2f) slipFor = 3;
    n.grip = slipFor > 0 ? 0 : 1;
  }
  said = n;
}

void Drive::hear(const Json& answer) {
  answers = true;
  nativeOnly = answer["native_ble"].yes(false);
  const Json& s = answer["state"];
  sleeping = s.kind == Json::OBJECT ? answer["age_s"].value(1e9f) : 1e9f;
  if (sleeping > std::max(2.0f, answer["stale_s"].value(2))) return;

  const auto mphOf = [](const Json& v) { const float f = v.value(0); return f > 0 && f < 200 ? f : 0; };
  heard = std::min(fabsf(s["v_mph"].value(0)), 200.0f);  // a stopped truck says -0
  engaged = s["engaged"].yes();
  const Json& c = s["control"];
  paused = c["paused"].yes();
  off = !c["aicbm_enabled"].yes(c["acbm_enabled"].yes(true));
  sunny = !c["dashcam"].yes(false);
  automatic = c["features"]["autospeed"]["on"].yes();
  offset = offsetSaid = std::clamp((int)lroundf(s["auto_speed"]["offset_mph"].value(0)), -20, 30);
  limitUsed = mphOf(s["auto_speed"]["limit_mph"]);
  set = (int)lroundf(mphOf(s["saved_mph"]));
  if (!set) set = (int)lroundf(mphOf(s["cluster_mph"]));
  target = engaged ? mphOf(s["target_mph"]) : 0;
  limit = s["speed_limit"]["valid"].yes() ? mphOf(s["speed_limit"]["mph"]) : 0;

  const std::string& by = s["source"].text;
  why = !engaged ? STEADY : by == "sccVision" || by == "sccMap" ? CURVE : by == "leadPrebrake" ? CAR : by == "alphaHint" ? MODEL_SLOWS : STEADY;
  lead = std::clamp(s["lead"]["d_m"].value(0), 0.0f, 250.0f);
  leadMph = lead > 0 ? s["lead"]["v_mph"].value() : 0;
  leadSeconds = lead > 0 && heard > 5 ? lead / (heard * MS) : 0;
  const std::string& side = s["blind_spot"].text;
  besideLeft = side.find('L') != std::string::npos; besideRight = side.find('R') != std::string::npos;
  const std::string& to = s["lane_change"]["to"].text;
  laneTo = to == "left" ? -1 : to == "right" ? 1 : 0;
  laneWaits = laneTo && s["lane_change"]["state"].text == "preLaneChange";
  const Json& a = s["alert"];
  hearAlert(a["title"].text.substr(0, 80), a["detail"].text.substr(0, 80), a["status"].text, a["size"].text, a["event"].text);
  notice = s["notice"].text == "greenLight" ? GREEN_LIGHT : s["notice"].text == "leadDepart" ? LEAD_LEFT : NO_NOTICE;
  light = (int)s["light"].value(-1);
  reverse = s["gear"].text == "reverse"; parked = s["gear"].text == "park";
  steer = s["steer_deg"].value();
  hearTruck(s["truck"]);
  const Json& sensors = s["behind"]["near"];
  sensed = sensors.list.size() == 4;
  for (int i = 0; i < 4; i++) near[i] = sensed ? std::clamp((int)sensors.at(i).value(15), 1, 15) : 15;
  const std::string& cross = s["behind"]["cross"].text;
  crossLeft = cross.find('L') != std::string::npos; crossRight = cross.find('R') != std::string::npos;

  // the map
  const Json& map = s["map"];
  street = map["road"].text.substr(0, 40);
  oneWay = map["one_way"].yes();
  const Json &spot = map["here"], &lat = spot["lat"], &lon = spot["lon"];
  here.known = lat.kind == Json::NUMBER && lon.kind == Json::NUMBER && fabs(lat.number) < 85 && fabs(lon.number) < 179 && std::isfinite(spot["head"].value());
  if (here.known && (here.lat != lat.number || here.lon != lon.number || here.way.empty())) {  // it says so twice a second, and we ask more often
    here.lat = lat.number; here.lon = lon.number; here.head = spot["head"].value() * (float)M_PI / 180; here.age = map["age_s"].value(0); here.news++;
    here.way.clear();
    for (const Json& p : map["way"].list) {
      const float e = p.at(0).value(), n = p.at(1).value();
      if (std::isfinite(e) && std::isfinite(n) && fabsf(e) < 4000 && fabsf(n) < 4000 && here.way.size() < 300) here.way.push_back({e, n});
    }
  }
  const Json& bend = map["curve"];
  bendMph = bend.kind == Json::OBJECT ? (int)std::clamp(bend["mph"].value(0), 0.0f, 90.0f) : 0;
  if (bendMph) { bendIn = std::max(0.0f, bend["in_m"].value(0) - map["age_s"].value(0) * heard * MS); bendRight = bend["side"].text == "R"; }
  const int coming = (int)lroundf(mphOf(s["speed_limit"]["ahead_mph"]));
  if (coming != limitHeard) { limitHeard = coming; limitFor = clock; }
  const bool steady = coming && coming != (int)lroundf(limit) && clock - limitFor > 1.2f;  // now and then it names a wrong one for a moment
  if (steady) {
    const float to = s["speed_limit"]["ahead_m"].value(0);
    // it says so once a second or slower: only take what is really new
    if (nextLimit != coming || fabsf(to - limitSaid) > 0.5f) { nextLimitIn = to; limitSaid = to; }
  }
  nextLimit = steady ? coming : 0;

  does = s["a_ego"].value();
  const Json& model = s["model"];
  seeLanes(model, map);
  mapped = map.kind == Json::OBJECT && (!street.empty() || map["lanes"].value(0) > 0);
  bigRoad = map["big"].yes();
  wants = model["desired_accel"].value(s["plan"]["a_target"].value());
  modelMph = s["plan"]["model_v_mph"].value();
  braking = s["brake"].yes() || (heard > 2 && does < -0.7f);

  lanes.clear(); edges.clear();
  for (const Json& l : model["lanes"].list) lanes.push_back(lineOf(l["pts"], l["p"].value(0)));
  for (const Json& e : model["edges"].list) edges.push_back(lineOf(e, 1));
  path = lineOf(model["path"], 1);
  // The model aims its path by speed: at a light it shrinks to nothing. Then the road stays as it was.
  const auto& p = path.at;
  if (heard > 4 && p.size() >= 3 && p.back().first > 15) {
    size_t k = 0;
    const auto &a = p[p.size() - 2], &b = p.back();
    const float slope = std::clamp((b.second - a.second) / (b.first - a.first), -1.0f, 1.0f);
    for (int i = 0; i < FAR + 2; i++) {
      while (k + 2 < p.size() && p[k + 1].first < i) k++;
      next[i] = i >= b.first ? b.second + slope * (i - b.first)
                             : p[k].second + (p[k + 1].second - p[k].second) * std::clamp((i - p[k].first) / (p[k + 1].first - p[k].first), 0.0f, 1.0f);
    }
    const float here = next[0];
    for (float& v : next) v -= here;
  }

  curveIn = NAN; bends = 0;
  if (why != CURVE) inCurve = false;
  if (why == CURVE) {  // where the road ahead starts to turn, seen from here
    for (int i = 0; i + 24 < 100; i += 2) {
      const float turn = (next[i + 24] - 2 * next[i + 12] + next[i]) / 144;  // 1 / radius, to the left
      if (fabsf(turn) < 1 / 260.0f) continue;
      bends = turn < 0 ? 1 : -1;
      curveIn = heard > 5 ? std::max(0, i) / (heard * MS) : NAN;
      break;
    }
    if (curveIn <= 0.5f) inCurve = true;
    if (inCurve) curveIn = 0;  // until A-ICBM is done with it, also when the road straightens out
  }
}

void Drive::follow(float dt, float silence) {
  clock += dt;
  sleeping += dt;
  answers = silence < 2.5f;
  const bool well = answers && sleeping < 2.5f;
  if (well) { if (mode != LIVE) mph = heard; mode = LIVE; away = 0; }
  else {
    away += dt;
    if (mode == LIVE) mode = LOST;
    if (mode != LOST || away > 20) mode = LOOKING;
  }
  if (mode != LIVE) {  // nothing here may pass for a reading, or keep the road moving
    mph = limit = target = lead = leadSeconds = leadMph = 0;
    wants = does = modelMph = curveIn = NAN;
    why = STEADY; engaged = braking = besideLeft = besideRight = paused = off = nativeOnly = false;
    street.clear(); nextLimit = bendMph = 0; here.known = false;
    reverse = parked = sensed = crossLeft = crossRight = false; steer = NAN;
    alert = {}; laneTo = 0; laneWaits = laneBlocked = false; notice = NO_NOTICE;
    lanes.clear(); edges.clear(); path.at.clear();
    truck = said = Truck(); gasFor = slipFor = 0;
    return;
  }

  for (float Shape::* const i : {&Shape::left, &Shape::right, &Shape::coming}) {
    const float to = (float)count[i == &Shape::left ? 0 : i == &Shape::right ? 1 : 2];
    drawn.*i += (to - drawn.*i) * std::min(1.0f, dt * 2.4f);
  }
  // the truck: what moves goes along smoothly, and gas slowly
  const Truck was = truck;
  truck = said;
  slipFor = std::max(0.0f, slipFor - dt);
  for (float Truck::* const v : {&Truck::rpm, &Truck::wheelKw, &Truck::faster, &Truck::left, &Truck::pedal, &Truck::brake})
    if (std::isfinite(was.*v) && std::isfinite(said.*v)) truck.*v = was.*v + (said.*v - was.*v) * std::min(1.0f, dt * 8);
  gasFor = std::isfinite(said.gas) ? gasFor + dt : 0;
  if (gasFor > dt && std::isfinite(was.gas)) truck.gas = was.gas + (said.gas - was.gas) * dt / std::clamp(gasFor, 1.0f, 60.0f);
  bendIn = std::max(0.0f, bendIn - heard * MS * dt); nextLimitIn = std::max(0.0f, nextLimitIn - heard * MS * dt);

  mph += (heard - mph) * std::min(1.0f, dt * 7);
  if (fabsf(heard - mph) < 0.05f) mph = heard;
  const float v = mph * MS;
  if (!reverse) along += v * dt;
  if (v > 0.7f && !reverse) {
    for (int i = 0; i < FAR + 2; i++) now[i] += (next[i] - now[i]) * std::min(1.0f, dt * 5);
    turned -= 2 * now[20] / 400 * v * dt;  // how much the first 20 metres turn
  }

  // A fast road looks like a highway. New scenery starts far ahead and is driven into.
  const bool fast = mapped ? bigRoad : onHighway ? !(limit > 0 ? limit < 55 : mph < 50) : (limit > 0 ? limit >= 55 && mph > 45 : mph > 60);
  if (fast != onHighway && along > changesAt) { onHighway = fast; changesAt = along + 160; }

  // Night by the truck's light sensor, slowly enough for bridges and street lights.
  if (light >= 0) {
    darkFor = light <= 2 ? darkFor + dt : 0;
    lightFor = light == 5 ? lightFor + dt * 20 : light == 4 ? lightFor + dt : 0;
    if (darkFor > 5) isDark = true;
    if (lightFor > 20) isDark = false;
  }
  night += ((isDark ? 1 : 0) - night) * std::min(1.0f, dt * 0.8f);

  // How light it is, for the lamp. Not for every bridge or street light; and sooner brighter than darker, to stay readable.
  if (light >= 0 && light <= 5) {
    if (outside < 0) outside = (float)light;
    const float off = light - outside;
    otherFor = fabsf(off) < 0.02f ? 0 : otherFor + dt;
    if (otherFor > (off > 0 ? 1.0f : 3.0f)) outside += off * std::min(1.0f, dt * (off > 0 ? 1.5f : 0.5f));
  }
}
