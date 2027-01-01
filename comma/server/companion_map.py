#!/usr/bin/env python3
"""What the comma's downloaded map says about the road ahead, for the screens.

companion_server.py runs this as a program of its own while the truck is on, so that nothing here can hold up the rest.
Twice a second it puts the GPS position on the roads mapd downloaded (OpenStreetMap), follows your road ahead, and writes
what it found to a file in memory. Read-only: it changes nothing on the comma, and nothing goes to the internet. Only
"here" is a place, for the map on Tiny Tina's card; whoever can ask for /state gets it too. The rest is in metres from it.

    {"t": <monotonic>, "road": "I-10", "lanes": 5, "one_way": true, "big": true,
     "curve": {"in_m": 310, "side": "R", "mph": 40} or null, "streets": [{"in_m": 85, "side": "R", "name": "Oak St"}],
     "here": {"lat": <degrees>, "lon": <degrees>, "head": <degrees from north>}, "way": [[east, north], ...]}

lanes 0 and an empty road: the map doesn't say. A road is followed straight on: the map can't know where you will turn.
"""

from __future__ import annotations

import json
import math
import os
import re
import sys
import time
from typing import Any, Iterable

MAPS = "/data/media/0/osm/offline"
OUT = "/dev/shm/companion_map.json"
SCHEMA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "offline.capnp")
MS_TO_MPH = 2.2369363
LAT_M, LON_M = 110540.0, 111320.0  # metres in a degree; the second times cos(latitude)
TILE, GROUP = 0.25, 2              # degrees: a file, and the folder it is in
REACH = 2200.0                     # m around the truck that are kept
MOVED = 900.0                      # m after which they are read again
CELL = 60.0

Point = tuple[float, float]


def called(name: str, ref: str) -> str:
    """What people call a road: I-10, not Lake Shore Freeway."""
    ref = (ref or "").split(";")[0].strip()
    if re.fullmatch(r"I[ -]?\d+", ref):
        return ref.replace(" ", "-")
    out = (name or "").strip()
    for long, short in ((" Street", " St"), (" Avenue", " Ave"), (" Road", " Rd"), (" Highway", " Hwy"), (" Boulevard", " Blvd"),
                        (" Drive", " Dr"), (" Lane", " Ln"), (" Court", " Ct"), (" Parkway", " Pkwy")):
        if out.endswith(long):
            out = out[: -len(long)] + short
    for long, short in (("East ", "E "), ("West ", "W "), ("North ", "N "), ("South ", "S ")):
        if out.startswith(long) and out.count(" ") >= 2:
            out = short + out[len(long):]
    return out or ref


def turn(a: float, b: float) -> float:
    """From heading a to b in degrees, right is positive."""
    return (b - a + 180) % 360 - 180


def heading(a: Point, b: Point) -> float:
    return math.degrees(math.atan2(b[0] - a[0], b[1] - a[1])) % 360


class Roads:
    """Roads as a graph, in metres east and north of some point. Each: name, ref, lanes, one_way, limit (mph), pts."""

    def __init__(self, roads: Iterable[dict[str, Any]]):
        self.roads = [r for r in roads if len(r["pts"]) >= 2]
        self.at: dict[Point, list[tuple[int, int]]] = {}
        self.cells: dict[tuple[int, int], set[tuple[int, int]]] = {}
        for i, r in enumerate(self.roads):
            for k, p in enumerate(r["pts"]):
                self.at.setdefault(p, []).append((i, k))
            for k, (a, b) in enumerate(zip(r["pts"], r["pts"][1:])):
                n = int(math.dist(a, b) / CELL) + 1
                for j in range(n + 1):
                    x, y = a[0] + (b[0] - a[0]) * j / n, a[1] + (b[1] - a[1]) * j / n
                    self.cells.setdefault((int(x // CELL), int(y // CELL)), set()).add((i, k))

    def match(self, p: Point, head: float, last: int = -1) -> tuple[int, int, bool, Point, float] | None:
        """The road that runs your way here: its number, the piece of it, forward or not, the nearest point, how far."""
        cx, cy = int(p[0] // CELL), int(p[1] // CELL)
        near = {s for x in (-1, 0, 1) for y in (-1, 0, 1) for s in self.cells.get((cx + x, cy + y), ())}
        best = None
        for i, k in near:
            r = self.roads[i]
            a, b = r["pts"][k], r["pts"][k + 1]
            dx, dy = b[0] - a[0], b[1] - a[1]
            u = min(1.0, max(0.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / max(dx * dx + dy * dy, 1e-6)))
            q = (a[0] + dx * u, a[1] + dy * u)
            off = math.dist(p, q)
            diff = abs(turn(head, heading(a, b)))
            forward = diff <= 90
            diff = min(diff, 180 - diff)
            if off > 28 or diff > 45 or (r["one_way"] and not forward):
                continue
            cost = off + 0.15 * diff - (6 if i == last else 0)
            if best is None or cost < best[0]:
                best = (cost, (i, k, forward, q, off))
        return best[1] if best else None

    def ahead(self, m: tuple[int, int, bool, Point, float], far: float) -> tuple[list[Point], list[int], list[tuple[float, Point, int]]]:
        """The way on: its points, the road each piece belongs to, and the junctions (metres ahead, where, on which piece)."""
        i, k, fwd, p, _ = m
        pts, own, nodes, s = [p], [], [], 0.0
        k += 1 if fwd else 0
        for _ in range(600):
            q = self.roads[i]["pts"][k]
            d = math.dist(pts[-1], q)
            if d > 0.3:
                s += d
                pts.append(q)
                own.append(i)
            if s >= far:
                break
            here = self.roads[i]["pts"]
            if len(self.at[q]) > 1 and len(pts) > 1:
                nodes.append((s, q, len(pts) - 1))
            j = k + (1 if fwd else -1)
            if 0 <= j < len(here):
                k = j
                continue
            back = here[k - (1 if fwd else -1)]
            h, best = heading(back, q), None
            for r, kk in self.at[q]:
                for f in (True, False):
                    jj = kk + (1 if f else -1)
                    road = self.roads[r]
                    if r == i or not 0 <= jj < len(road["pts"]) or (road["one_way"] and not f):
                        continue
                    t = abs(turn(h, heading(q, road["pts"][jj])))
                    if road["name"] and road["name"] == self.roads[i]["name"]:
                        t -= 12
                    if t < 50 and (best is None or t < best[0]):
                        best = (t, r, jj, f)
            if best is None:
                break
            _, i, k, fwd = best
        return pts, own, nodes

    def streets(self, pts: list[Point], own: list[int], nodes: list[tuple[float, Point, int]], reach: float = 260.0) -> list[dict[str, Any]]:
        """The named roads that cross yours or leave it, nearest first."""
        mine = {called(self.roads[i]["name"], self.roads[i]["ref"]) for i in own}
        out: list[dict[str, Any]] = []
        for s, q, n in nodes:
            if s > reach:
                break
            h, sides, name = heading(pts[n - 1], q), set(), ""
            for r, k in self.at[q]:
                road = self.roads[r]
                label = called(road["name"], road["ref"])
                if r in own or label in mine:
                    continue
                for j in (k - 1, k + 1):
                    if 0 <= j < len(road["pts"]):
                        t = turn(h, heading(q, road["pts"][j]))
                        if 35 < abs(t) < 150:
                            sides.add("R" if t > 0 else "L")
                            name = name or label
            if sides and not (out and s - out[-1]["in_m"] < 12):
                out.append({"in_m": round(s), "side": "".join(sorted(sides)), "name": name})
        return out[:6]


def every(pts: list[Point], step: float) -> list[Point]:
    out, left = [pts[0]], step
    for a, b in zip(pts, pts[1:]):
        d = at = math.dist(a, b)
        while at >= left:
            at -= left
            u = (d - at) / d
            out.append((a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u))
            left = step
        left -= at
    return out


def curve_ahead(pts: list[Point], own: list[int], mph: float, reach: float = 480.0) -> dict[str, Any] | None:
    """The first bend that is too tight for this speed: metres to it, its side, and what it is good for."""
    if mph < 25 or len(pts) < 3:
        return None
    s = 0.0
    for n in range(1, len(pts) - 1):  # where the way on makes a corner from one road to another, it is only a guess
        s += math.dist(pts[n - 1], pts[n])
        if own[n - 1] != own[n] and abs(turn(heading(pts[n - 1], pts[n]), heading(pts[n], pts[n + 1]))) > 22:
            pts = pts[: n + 1]
            break
        if s > reach + 200:
            break
    p = every(pts, 10.0)
    if len(p) < 9:
        return None
    h = [heading(a, b) for a, b in zip(p, p[1:])]
    bend = [sum(turn(x, y) for x, y in zip(h[n: n + 6], h[n + 1: n + 6])) for n in range(len(h) - 5)]  # degrees in 50 m
    fits = [math.sqrt(2.4 * 50 / max(abs(math.radians(b)), 1e-3)) * MS_TO_MPH for b in bend]
    for n, f in enumerate(fits):
        if n * 10 > reach:
            return None
        if f < mph - 5 and f < 62:
            end = n
            while end + 1 < len(fits) and fits[end + 1] < mph and bend[end + 1] * bend[n] > 0:
                end += 1
            if abs(turn(h[n], h[min(end + 5, len(h) - 1)])) < 18:
                continue  # a kink in the drawing
            return {"in_m": n * 10 + 15, "side": "R" if bend[n] > 0 else "L", "mph": int(round(min(fits[n: end + 1]) / 5) * 5)}
    return None


class Reader:
    """The roads around a position, from mapd's files."""

    def __init__(self, maps: str = MAPS, schema: str = SCHEMA):
        import capnp

        capnp.remove_import_hook()
        self.schema, self.maps = capnp.load(schema).Offline, maps

    def file(self, lat: float, lon: float) -> str:
        la, lo = math.floor(lat / TILE) * TILE, math.floor(lon / TILE) * TILE
        return (f"{self.maps}/{math.floor(la / GROUP) * GROUP}/{math.floor(lo / GROUP) * GROUP}/"
                f"{la:.6f}_{lo:.6f}_{la + TILE:.6f}_{lo + TILE:.6f}")

    def around(self, lat: float, lon: float) -> Roads:
        ky, kx = LAT_M, LON_M * math.cos(math.radians(lat))
        dy, dx = REACH / ky, REACH / kx
        out, seen = [], set()
        for path in {self.file(lat + a * dy, lon + b * dx) for a in (-1, 0, 1) for b in (-1, 0, 1)}:
            try:
                with open(path, "rb") as fp:
                    data = fp.read()
                ways = self.schema.from_bytes_packed(data, traversal_limit_in_words=1 << 40).ways
            except Exception:  # noqa: BLE001  not downloaded, or half of it
                continue
            for w in ways:
                if w.maxLat < lat - dy or w.minLat > lat + dy or w.maxLon < lon - dx or w.minLon > lon + dx:
                    continue
                pts: list[Point] = []
                for n in w.nodes:
                    p = (round((n.longitude - lon) * kx, 1), round((n.latitude - lat) * ky, 1))
                    if not pts or pts[-1] != p:
                        pts.append(p)
                if len(pts) < 2 or (key := (pts[0], pts[-1], len(pts))) in seen:
                    continue
                seen.add(key)
                out.append({"name": w.name, "ref": w.ref, "lanes": int(w.lanes), "one_way": bool(w.oneWay),
                            "limit": round(w.maxSpeed * MS_TO_MPH), "pts": pts})
        return Roads(out)


class Tracker:
    """Follows the truck over the roads; `around` gives the roads near a latitude and longitude."""

    def __init__(self, around: Any):
        self.around = around
        self.roads: Roads | None = None
        self.origin = (0.0, 0.0)
        self.last, self.head = -1, None
        self.name, self.wait = "", 0

    def step(self, lat: float, lon: float, bearing: float, ms: float) -> dict[str, Any]:
        ky, kx = LAT_M, LON_M * math.cos(math.radians(self.origin[0]))
        p = ((lon - self.origin[1]) * kx, (lat - self.origin[0]) * ky)
        if self.roads is None or math.hypot(*p) > MOVED:
            self.roads, self.origin, self.last, p = self.around(lat, lon), (lat, lon), -1, (0.0, 0.0)
        if ms > 1.5 or self.head is None:  # standing still a GPS has no heading
            self.head = bearing
        m = self.roads.match(p, self.head, self.last)
        out: dict[str, Any] = {"road": "", "lanes": 0, "one_way": False, "big": False, "curve": None, "streets": [],
                               "here": {"lat": round(lat, 6), "lon": round(lon, 6), "head": round(self.head, 1)}, "way": []}
        if m is None:
            self.last, self.name = -1, ""
            return out
        self.last = m[0]
        r = self.roads.roads[m[0]]
        name = called(r["name"], r["ref"])
        self.wait = self.wait + 1 if name != self.name else 0
        if not self.name or self.wait >= 2:  # one position on the road beside yours doesn't rename it
            self.name, self.wait = name, 0
        pts, own, nodes = self.roads.ahead(m, 750.0)
        out.update(road=self.name, lanes=r["lanes"], one_way=r["one_way"],
                   big=r["one_way"] and (r["limit"] >= 55 or bool(re.match(r"I[ -]?\d", r["ref"] or ""))),
                   curve=curve_ahead(pts, own, ms * MS_TO_MPH), streets=self.roads.streets(pts, own, nodes),
                   way=[[round(x - p[0], 1), round(y - p[1], 1)] for x, y in pts[:300]])
        return out


def write(out: dict[str, Any], path: str = OUT) -> None:
    with open(path + ".tmp", "w", encoding="utf-8") as fp:
        json.dump(out, fp, separators=(",", ":"))
    os.replace(path + ".tmp", path)


def main() -> int:
    os.nice(19)
    sys.path[:0] = ["/data/openpilot", "/data/openpilot/openpilot"]
    import cereal.messaging as messaging
    from cereal.services import SERVICE_LIST

    names = [s for s in ("gpsLocationSP", "gpsLocationExternal", "gpsLocation") if s in SERVICE_LIST]
    if not names or not os.path.isdir(MAPS):
        print("[companion-map] no GPS or no downloaded maps here", flush=True)
        return 3
    sm, tracker, parent = messaging.SubMaster(names), Tracker(Reader().around), os.getppid()
    heard = {n: -1e9 for n in names}
    while os.getppid() == parent:  # it ends with the server
        began = time.monotonic()
        sm.update(0)
        for n in names:
            if sm.updated[n] and sm[n].hasFix and abs(sm[n].latitude) > 1:
                heard[n] = began
        best = next((n for n in names if began - heard[n] < 2.0), None)
        if best is not None:
            g = sm[best]
            write({"t": began, **tracker.step(g.latitude, g.longitude, g.bearingDeg, g.speed)})
        time.sleep(max(0.05, 0.5 - (time.monotonic() - began)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
