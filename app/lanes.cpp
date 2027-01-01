// How many lanes the road has, and which one is yours. The camera is good at what is beside you and poor at the far side
// of a wide road; the map often knows the total and never where you are. Together they make the best guess there is.
// It is only ever drawn, never shown as a number.
#include <algorithm>

#include "drive.h"

static float sideAt(const Json& points, float x) {  // metres to the left, x metres ahead
  for (size_t i = 0; i + 1 < points.list.size(); i++) {
    const float a = points.at(i).at(0).value(), b = points.at(i + 1).at(0).value();
    if (!(a <= x && x < b)) continue;
    const float p = points.at(i).at(1).value(), q = points.at(i + 1).at(1).value();
    return -(p + (q - p) * (x - a) / (b - a));  // the comma counts to the right
  }
  return NAN;
}

void Drive::seeLanes(const Json& model, const Json& map) {
  const float dt = std::clamp(clock - lanesAt, 0.0f, 0.5f);
  lanesAt = clock;
  const Json &lines = model["lanes"], &sides = model["edges"], &unsure = model["edge_std"];
  const float score[2] = {lines.at(1)["p"].value(0), lines.at(2)["p"].value(0)};
  if (heard > 8 && score[0] > 0.4f && score[1] > 0.4f) {  // my own lane is clear, so there is something to measure from
    const float k = std::min(1.0f, dt * 1.3f);
    for (int s = 0; s < 2; s++) {
      const float mine = sideAt(lines.at(1 + s)["pts"], 11), edge = sideAt(sides.at(s), 11), off = unsure.at(s).value(1.5f), next = lines.at(s * 3)["p"].value(0);
      if (!std::isfinite(mine) || !std::isfinite(edge)) continue;
      // From my line to the road's edge: about 3 m of shoulder when there is no lane there, 6.5 m when there is one.
      float n = std::clamp((fabsf(edge - mine) - 2.4f) / 3.6f, 0.0f, 5.0f), sure = 1 / (1 + off * off);
      if (next > 0.6f) { n = std::max(n, 1.0f); sure = std::max(sure, 0.5f); }  // it sees the line beyond
      else if (next < 0.15f && n < 0.8f) { n *= 0.5f; sure = std::max(sure, 0.7f); }
      seen[s] += (n - seen[s]) * k; trust[s] += (sure - trust[s]) * k;
    }
  }

  const bool mapped = map.kind == Json::OBJECT && !map["road"].text.empty();
  const int total = std::clamp((int)map["lanes"].value(0), 0, 12);
  const bool apart = total || mapped ? map["one_way"].yes() : onHighway;  // the other direction is somewhere else
  int want[3] = {0, 0, 1};  // to my left, to my right, coming towards me
  float best = 1e9f;
  const int mine = apart ? total : total / 2;  // of a road for both directions half is mine; a middle turn lane isn't
  for (int l = 0; l < 6; l++) {
    for (int r = 0; r < 6; r++) {
      const float dl = l - seen[0], dr = r - seen[1], n = l + r + 1;
      float cost = (apart ? trust[0] * dl * dl : 0) + trust[1] * dr * dr;
      if (total) cost += 0.8f * fabsf(n - std::max(1, mine));
      else if (apart) cost += 0.05f * fabsf(n - 3);
      else cost += 0.3f * l;
      if (cost < best) { best = cost; want[0] = l; want[1] = r; }
    }
  }
  want[2] = apart ? 0 : total ? std::max(1, total - want[0] - want[1] - 1) : std::clamp((int)lroundf(seen[0]) - want[0], 1, 3);

  if (std::equal(want, want + 3, count)) { for (int i = 0; i < 3; i++) maybe[i] = want[i]; maybeFor = 0; return; }
  if (!std::equal(want, want + 3, maybe)) { std::copy_n(want, 3, maybe); maybeFor = 0; }
  maybeFor += dt;
  if (maybeFor > (first ? 0.3f : 1.3f)) { std::copy_n(want, 3, count); first = false; }  // it has to be so for a moment
}
