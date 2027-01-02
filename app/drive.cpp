#include "drive.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

static const float MS = 0.44704f;  // metres a second in a mile an hour
static const double LOOP = 5200;
static const Bend BENDS[] = {{260, 95, 120}, {620, 90, -105}, {1900, 420, 900}, {4150, 100, 110}, {4650, 90, -120}};

static double local(double at) { return at - floor(at / LOOP) * LOOP; }
bool Drive::highway(double at) const {
  if (mode != DEMO) return at >= changesAt ? onHighway : !onHighway && changesAt > -1e8;
  const double s = local(at);
  return s >= 1000 && s < 3900;
}
Drive::Shape Drive::shape(double at) const {
  if (mode != DEMO) return drawn;
  return highway(at) ? Shape{1, 2, 0} : Shape{1, 1, 0};
}
void Drive::wayAhead(Way& w) const {
  if (mode != DEMO) { std::copy_n(now, FAR + 2, w); return; }
  float heading = 0, side = 0;
  for (int i = 0; i < FAR + 2; i++) { w[i] = side; heading += bendAt(along + i); side -= heading; }
}
static float limitAt(double at) { const double s = local(at); return s < 1000 ? 45 : s < 3900 ? 65 : 55; }

float Drive::bendAt(double at) const {
  const double s = local(at);
  for (const Bend& b : BENDS) {
    if (s < b.start || s > b.start + b.length) continue;
    const float in = (float)std::min(s - b.start, b.start + b.length - s), ease = std::min(1.0f, in / (b.length * 0.3f));
    return ease / b.radius;
  }
  return 0;
}

const char* Truck::opened() const {
  static const char* const names[][2] = {{"tailgate", "Tailgate"}, {"hood", "Hood"}, {"driver", "Your door"}, {"passenger", "Passenger's door"}, {"rear_left", "Rear left door"}, {"rear_right", "Rear right door"}};
  for (const auto& n : names) if (std::find(open.begin(), open.end(), n[0]) != open.end()) return n[1];
  return open.empty() ? nullptr : "A door";
}
int Truck::lowTire(float& psi, float& others) const {
  for (int i = 0; i < 4; i++) {
    others = (tire[0] + tire[1] + tire[2] + tire[3] - tire[i]) / 3; psi = tire[i];
    if (psi <= others - 5) return i;  // never when one of them isn't known
  }
  return -1;
}
Drive::Power Drive::power() const {
  if (!numbers() || !std::isfinite(truck.rpm)) return UNKNOWN;
  const bool engine = truck.rpm > 300;
  if (mph < 1) return engine ? GAS : STILL;
  return truck.wheelKw < -1.5f ? CHARGING : engine ? GAS : ELECTRIC;
}

int Drive::amount(int zone, int preset) {
  static const int all[ZONES][4] = {{-2, 0, 2, 5}, {-3, 0, 3, 8}, {-5, 0, 5, 10}};
  return all[zone][preset];
}
int Drive::zone() const {
  const float l = limitUsed > 0 ? limitUsed : limit;
  return l >= 55 ? 2 : l >= 35 || l <= 0 ? 1 : 0;
}
int Drive::presetOf(int v) const {
  for (int i = 0; i < 4; i++) if (amount(zone(), i) == v) return i;
  return -1;
}
void Drive::shortcuts(int (&v)[4]) const {
  if (automatic) {
    for (int i = 0; i < 4; i++) v[i] = amount(zone(), i);
  } else {
    const int c = std::clamp((int)lroundf(set / 5.0f) * 5, 25, 75);
    for (int i = 0; i < 4; i++) v[i] = c - 5 + i * 5;
  }
}
int Drive::chosen() const {
  if (automatic) return preset >= 0 && amount(zone(), preset) == offset ? preset : -1;
  int v[4]; shortcuts(v);
  for (int i = 0; i < 4; i++) if (v[i] == set) return i;
  return -1;
}
void Drive::plus(int by) {
  if (automatic) { offset = std::clamp(offset + by, -5, 15); preset = presetOf(offset); } else set = std::clamp(set + by, 20, 85);
}
void Drive::pick(int i) {
  int v[4]; shortcuts(v);
  if (automatic) { offset = v[i]; preset = i; } else set = v[i];
}
void Drive::toggleAuto() {
  if (automatic) set = std::clamp((int)lroundf(wanted()), 20, 85);
  automatic = !automatic;
}

bool Drive::backOut() {  // of a parking spot: past a car on the right side, with someone driving by
  const float t = clock;
  reverse = t < 17;
  const auto over = [&](float from, float to) { const float k = std::clamp((t - from) / (to - from), 0.0f, 1.0f); return k * k * (3 - 2 * k); };
  sensed = reverse && t > 0.5f;
  const float gap = 15 - 12.5f * over(4.5f, 8) + 14 * over(9, 10.5f);
  for (int i = 0; i < 4; i++) near[i] = 15;
  if (sensed) { near[2] = gap > 11.5f ? 15 : (int)gap; near[3] = gap > 3.6f ? 15 : (int)gap; }
  crossLeft = t > 11.5f && t < 15.5f; crossRight = false;
  if (!reverse) { steer = NAN; return false; }
  steer = 330 * over(1.5f, 4) - 330 * over(6.5f, 9) - 240 * over(9, 11);
  mph = 2.2f * over(1, 2.5f) * (1 - over(7.5f, 8.2f)) + 2 * over(9, 10) * (1 - over(11.5f, 12.2f)) + 2 * over(15.5f, 16.2f) * (1 - over(16.3f, 17));
  limit = target = lead = leadSeconds = 0; why = STEADY; engaged = braking = besideLeft = besideRight = false;
  wants = does = modelMph = curveIn = NAN;
  lanes.clear(); edges.clear(); path.at.clear(); street.clear(); nextLimit = bendMph = 0;
  if (t + 0.05f >= 17) { engaged = true; does = 0; }
  return true;
}

void Drive::pretend(float dt) {
  if (clock == 0) { offset = 3; preset = 2; set = 45; does = 0; automatic = engaged = true; }
  mode = DEMO; away = 0;
  alert = {}; laneTo = 0; laneWaits = laneBlocked = false; notice = NO_NOTICE;
  clock += dt;
  truck.rpm = 0; truck.wheelKw = 0; truck.gas = 88 - fmodf(clock, 1200) / 60; truck.outside = 29; truck.inside = 71; truck.engine = 192; truck.battery = 62 + 6 * sinf(clock / 25);
  for (int i = 0; i < 4; i++) truck.tire[i] = i == 2 ? 34 : 35;
  if (fmodf(clock, 300) > 200) truck.tire[2] = 27;  // to show the warning
  truck.faster = truck.left = truck.pedal = truck.brake = truck.rear = 0; truck.braking = 0; truck.grip = 1; truck.mode = "Eco"; truck.hour = 7; truck.minute = 42; truck.doors = true; mpg = 41;
  if (backOut()) return;
  // a shortcut picked on one road becomes the same shortcut on the next
  const float now = limitAt(along);
  if (now != limit) { const int i = automatic ? chosen() : -1; limit = now; if (i >= 0) pick(i); }

  const float want = paused ? ms / MS : wanted();
  lead = 0;
  float go = want * MS;
  target = want; why = STEADY; curveIn = 0;
  for (const Bend& b : BENDS) {
    double to = b.start - local(along);
    if (to < -b.length) to += LOOP;
    const float fits = sqrtf(2.5f * fabsf(b.radius)), gap = std::max(0.0f, (float)to);
    if (paused || fits >= want * MS - 0.5f || gap > 200) continue;
    const float may = sqrtf(fits * fits + 2 * 1.15f * gap);
    if (may < std::max(ms, fits) + 3) { why = CURVE; target = floorf(fits / MS); curveIn = gap / std::max(ms, 1.0f); bends = b.radius > 0 ? 1 : -1; }
    go = std::min(go, may);
  }

  // someone slower on the highway for a while
  const double s = local(along);
  if (leadAt < 0 && s > 2450 && s < 2460) { leadAt = along + 130; leadMs = 56 * MS; }
  if (leadAt >= 0) {
    leadMs += ((s > 3250 ? 80 : 56) * MS - leadMs) * std::min(1.0f, dt * 0.4f);
    leadAt += leadMs * dt;
    lead = (float)(leadAt - along);
    if (lead > 170 || lead < 4) { leadAt = -1; lead = 0; }
    else {
      leadSeconds = lead / std::max(ms, 1.0f); leadMph = leadMs / MS;
      const float follow = leadMs + (lead - 1.7f * leadMs) * 0.22f;
      if (!paused && follow < go) { go = follow; if (lead < 110) { why = CAR; target = roundf(std::min(want, leadMs / MS)); } }
    }
  }
  besideRight = s > 1450 && s < 1640; besideLeft = s > 3480 && s < 3640;

  // what BluePilot would say: a lane change that has to wait, looking away for too long, and the two worst
  if (clock < 21) notice = GREEN_LIGHT;
  if (s > 1330 && s < 1760) { laneTo = 1; laneWaits = s < 1640; if (besideRight) hearAlert("Car Detected in Blindspot", "", "prompt", "small", "laneChangeBlocked"); }
  if (s > 2000 && s < 2090) hearAlert("Pay Attention", "", "normal", "small", "driverDistracted1");
  else if (s >= 2090 && s < 2190) hearAlert("Pay Attention", "Driver Distracted", "prompt", "mid", "driverDistracted2");
  else if (s >= 2190 && s < 2300) hearAlert("DISENGAGE IMMEDIATELY", "Driver Distracted", "critical", "full", "driverDistracted3");
  else if (s > 3960 && s < 4030) hearAlert("Touch Steering Wheel", "Driver Unresponsive", "prompt", "mid", "driverUnresponsive2");
  else if (s > 4300 && s < 4370) hearAlert("TAKE CONTROL IMMEDIATELY", "LKAS Fault: Restart the Car", "critical", "full", "steerUnavailable");
  else if (s > 4430 && s < 4500) hearAlert("BRAKE!", "Risk of Collision", "critical", "full", "fcw");

  if (clock < 27) go = 0;  // at a light first, where someone stops close behind
  sensed = mph < 11.5f;
  if (sensed && clock > 18.5f) {
    const float closer = std::min(1.0f, (clock - 18.5f) / 3), off = (float)(along - lightAt) * 1.6f;
    const int l = (int)lroundf(11 - 6 * closer + off), r = (int)lroundf(13 - 6 * closer + off);
    near[1] = l > 11 ? 15 : l; near[2] = r > 11 ? 15 : r;
  }
  if (clock < 27) lightAt = along;

  const float a = std::clamp((go - ms) * 1.1f, -2.4f, 1.3f);
  wants = a; does += (a - does) * std::min(1.0f, dt * 2.2f);
  braking = a < -0.55f;
  ms = std::max(0.0f, ms + a * dt);
  mph = ms / MS;
  modelMph = std::max(0.0f, mph + wants * 2 / MS);
  along += ms * dt;
  turned += bendAt(along) * ms * dt;
  truck.faster = does / 9.81f; truck.left = -bendAt(along) * ms * ms / 9.81f; steer = -bendAt(along) * 2700;
  truck.wheelKw = (1700 * does + 180 + 0.45f * ms * ms) * ms / 1000;
  wasGas = truck.wheelKw > (wasGas ? 9 : 17); truck.rpm = wasGas ? 1100 + truck.wheelKw * 38 : 0;
  truck.pedal = std::max(0.0f, truck.wheelKw * 1.1f); truck.braking = does < -1.1f; truck.brake = std::max(0.0f, -does - 0.4f) * 900; truck.rear = does > 0.5f ? does * 220 : 0;
  const float t = fmodf(clock, 150);  // a day every two and a half minutes
  night = std::clamp(std::min((t - 68) / 7, (148 - t) / 7), 0.0f, 1.0f);
  outside = 5 * (1 - night);

  // what the map would say
  street = s < 1000 ? "County Rd 9" : s < 3900 ? "I-75" : "Mill Rd";
  nextLimit = bendMph = 0;
  for (const double to : {1000 - s, 3900 - s}) if (to > 0 && to < 400) { nextLimit = (int)limitAt(along + to + 1); nextLimitIn = (float)to; }
  for (const Bend& b : BENDS) if (const double to = b.start - s; to > 0 && to < 480 && fabsf(b.radius) < 300) { bendIn = (float)to; bendRight = b.radius > 0; bendMph = (int)lroundf(sqrtf(2.4f * fabsf(b.radius)) / MS / 5) * 5; }

  // what the model would see of this road
  Way w; wayAhead(w);
  const bool hw = highway(along);
  const auto draw = [&](float l, float sure) {
    Line q; q.sure = sure;
    for (int x = 0; x <= 90; x += 6) q.at.push_back({(float)x, w[x] + l});
    return q;
  };
  lanes = {draw(5.55f, hw ? 0.9f : 0.2f), draw(1.85f, 0.98f), draw(-1.85f, 0.98f), draw(-5.55f, hw ? 0.9f : 0.2f)};
  edges = {draw(hw ? 8.4f : 5.9f, 1), draw(hw ? -11.4f : -5.9f, 1)};
  path = draw(0, 1);
}
