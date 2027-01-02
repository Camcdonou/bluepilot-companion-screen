#!/usr/bin/env python3
"""Host unit tests for comma/server/companion_server.py.

Run:
  python3 comma/tests/test_server.py -v
"""

from __future__ import annotations

import json
import math
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import urllib.error
import urllib.request
from types import SimpleNamespace

SERVER_DIR = pathlib.Path(__file__).resolve().parent.parent / "server"
sys.path.insert(0, str(SERVER_DIR))

import companion_server as cs  # noqa: E402
import companion_map as cm  # noqa: E402


class TestControlGateAndHttp(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.state_path = self.root / "state.json"
        self.ctrl_path = self.root / "control.json"
        self.pin_path = self.root / "dash.pin"
        self.pin_path.write_text("1234\n", encoding="utf-8")

    def test_control_gate_validation_and_cruise_mph(self) -> None:
        gate = cs.ControlGate(str(self.ctrl_path), str(self.pin_path))

        code, out = gate.handle(b'{"pin":"0000","paused":true}')
        self.assertEqual(code, 403)
        self.assertEqual(out["error"], "wrong PIN")

        # Valid cruise_mph
        code, out = gate.handle(b'{"pin":"1234","cruise_mph":72}')
        self.assertEqual(code, 202)
        self.assertIn("seq", out)
        written = json.loads(self.ctrl_path.read_text(encoding="utf-8"))
        self.assertEqual(written["cruise_mph"], 72)
        code, _ = gate.handle(b'{"pin":"1234","cruise_mph":15}')  # the slowest that the truck takes
        self.assertEqual(code, 202)
        self.assertEqual(written["seq"], out["seq"])

        # Out of range / bool / float rejected with 400
        for bad in (
            b'{"pin":"1234","cruise_mph":14}',
            b'{"pin":"1234","cruise_mph":86}',
            b'{"pin":"1234","cruise_mph":true}',
            b'{"pin":"1234","cruise_mph":72.5}',
            b'{"pin":"1234","cruise_mph":"72"}',
        ):
            code, out = gate.handle(bad)
            self.assertEqual(code, 400, f"expected 400 for {bad!r}, got {code} {out}")
            self.assertIn("15-85", out["error"])

        # Valid autospeed_offset_mph (-5..15)
        code, out = gate.handle(b'{"pin":"1234","autospeed_offset_mph":10}')
        self.assertEqual(code, 202)
        written = json.loads(self.ctrl_path.read_text(encoding="utf-8"))
        self.assertEqual(written["autospeed_offset_mph"], 10)

        code, out = gate.handle(b'{"pin":"1234","autospeed_offset_mph":-5}')
        self.assertEqual(code, 202)
        written = json.loads(self.ctrl_path.read_text(encoding="utf-8"))
        self.assertEqual(written["autospeed_offset_mph"], -5)

        for bad_off in (
            b'{"pin":"1234","autospeed_offset_mph":-6}',
            b'{"pin":"1234","autospeed_offset_mph":16}',
            b'{"pin":"1234","autospeed_offset_mph":true}',
            b'{"pin":"1234","autospeed_offset_mph":5.5}',
        ):
            code, out = gate.handle(bad_off)
            self.assertEqual(code, 400, f"expected 400 for {bad_off!r}, got {code} {out}")

        # Feature toggle + pause
        code, out = gate.handle(b'{"pin":"1234","paused":false,"features":{"antiSurge":false}}')
        self.assertEqual(code, 202)
        written = json.loads(self.ctrl_path.read_text(encoding="utf-8"))
        self.assertEqual(written["features"], {"antiSurge": False})
        self.assertFalse(written["paused"])

        # 5 wrong PINs trigger 429 lockout
        for _ in range(cs.PIN_MAX_FAILS):
            code, _ = gate.handle(b'{"pin":"9999","paused":true}')
            self.assertEqual(code, 403)
        code, out = gate.handle(b'{"pin":"1234","paused":true}')
        self.assertEqual(code, 429)
        self.assertIn("locked", out["error"])

    def test_http_state_and_enrichment(self) -> None:
        self.state_path.write_text(
            json.dumps({
                "t": 12.3, "engaged": True, "v_mph": 65.0, "cluster_mph": 65, "saved_mph": 65,
            }),
            encoding="utf-8",
        )
        drive = cs.Drive()
        drive.map = SimpleNamespace(latest=lambda _now: {"road": "Main St"})
        gate = cs.ControlGate(str(self.ctrl_path), str(self.pin_path))
        srv = cs.make_server("127.0.0.1", 0, cs.make_handler(str(self.state_path), gate=gate, drive=drive))
        port = srv.server_address[1]
        t = threading.Thread(target=srv.serve_forever, daemon=True)
        t.start()
        self.addCleanup(srv.shutdown)
        self.addCleanup(srv.server_close)

        with urllib.request.urlopen(f"http://127.0.0.1:{port}/state", timeout=2.0) as resp:
            self.assertEqual(resp.status, 200)
            env = json.loads(resp.read().decode("utf-8"))
        self.assertTrue(env["control_ok"])
        self.assertLess(env["age_s"], 1.0)
        self.assertEqual((env["state"]["saved_mph"], env["state"]["map"]), (65, {"road": "Main St"}))

        req = urllib.request.Request(
            f"http://127.0.0.1:{port}/control",
            data=b'{"pin":"1234","cruise_mph":70}',
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=2.0) as resp:
            self.assertEqual(resp.status, 202)
            body = json.loads(resp.read().decode("utf-8"))
        self.assertGreater(body["seq"], 0)


class TestBluePilot8(unittest.TestCase):
    # from a recorded drive on bus 0, at 68 km/h with all doors closed
    DRIVE = {0x202: "0700029c60881a8025820e3371b3dc8e", 0x242: "0075203cf3000001", 0x35E: "00c04063a1902800",
             0x3B3: "4488c20c10000002", 0x434: "4280100020ffd168", 0x07D: "0000fb40001f2809268e2c720a960929"}

    def test_truck_readings(self) -> None:
        t = cs.TruckReader()
        self.assertIsNone(t.readings(0.0))
        t.heard({a: bytes.fromhex(d) for a, d in self.DRIVE.items()}, 100.0)
        r = t.readings(101.0)
        self.assertEqual((r["v12"], r["open"], r["rpm"], r["wheel_kw"]), (15.2, [], None, None))
        self.assertAlmostEqual(r["fuel_pct"], 64.5, delta=0.5)
        self.assertAlmostEqual(r["cabin_c"], 23, delta=1)
        t.heard({0x3B3: bytes.fromhex("4588c20c10000022"), 0x242: b"\x00", 0x434: b"\xff" * 8}, 102.0)
        r = t.readings(102.0)
        self.assertEqual((r["open"], r["v12"], r["fuel_pct"]), (["tailgate", "driver"], None, None))
        self.assertIsNone(t.readings(200.0))

    def test_more_truck_readings(self) -> None:
        def message(*parts: tuple[int, int, int]) -> bytes:  # start bit, length and raw value, as in the DBC
            x = 0
            for start, length, value in parts:
                x |= value << (64 - ((start // 8) * 8 + 7 - start % 8) - length)
            return x.to_bytes(8, "big") + b"\xaa" * 8  # CAN FD messages go on
        t = cs.TruckReader()
        t.heard({0x077: message((49, 10, 540), (43, 10, 483)), 0x204: message((1, 10, 236), (28, 13, 890)), 0x165: message((5, 2, 2)),
                 0x420: bytes.fromhex("fe1f00310bf0061801ba8ff9e8f862f1"), 0x263: bytes.fromhex("a01da00000a91000"),
                 0x430: message((15, 24, 12345)), 0x084: bytes.fromhex("1a00016c2a2f1400"),
                 0x217: message((6, 15, 5000), (22, 15, 5010), (38, 15, 4990), (54, 15, 5000))}, 100.0)
        r = t.readings(101.0)
        self.assertEqual((r["accel"], r["pedal_pct"], r["rpm"], r["brake_pedal"]), (1.0, 23.6, 1780, True))
        self.assertAlmostEqual(r["accel_left"], -1.0, delta=0.02)
        self.assertEqual((r["mode"], r["awd_nm"], r["odo_km"], r["clock"]), ("Eco", 474, 12345, [20, 42]))
        self.assertEqual(r["wheels"], [50.0, 50.1, 49.9, 50.0])
        self.assertIsNone(r["tires_kpa"])
        # what Ford sends for "don't know"
        t.heard({0x077: message((49, 10, 1022), (43, 10, 1023)), 0x204: message((1, 10, 1023)), 0x165: message((5, 2, 0)), 0x420: b"\xff" * 8,
                 0x263: b"\xff" * 8, 0x084: b"\xff" * 8}, 102.0)
        r = t.readings(102.0)
        self.assertEqual([r[k] for k in ("accel", "accel_left", "pedal_pct", "brake_pedal", "mode", "awd_nm", "clock")], [None] * 7)

    def test_readings_from_the_adapter(self) -> None:
        e = cs.Drive()
        e.truck = cs.TruckReader()
        # recorded on the truck, parked
        hs2 = {"07B": "7FA186D800000000", "156": "5B00002103000000", "24C": "4BA0830F7700FE00", "3B5": "00D200D400D900DC"}
        out = e.add({"hs2": hs2}, 100.0)
        self.assertNotIn("hs2", out)
        self.assertEqual(out["truck"]["tires_kpa"], {"lf": 210, "rf": 212, "lr": 220, "rr": 217})
        self.assertEqual(out["truck"]["coolant_c"], 31)
        self.assertTrue(30 < out["truck"]["hv_soc_pct"] < 80)
        self.assertIsNone(e.add({}, 110.0)["truck"])  # it stopped sending them
        for odd in ("x", 5, [1], {"3B5": None}, {"3B5": "zz"}, {"3B5": "00"}, {"no": "00"}, {"083": "0011223344556677"}):
            self.assertIsNone(e.add({"hs2": odd}, 200.0)["truck"])

    def test_readings_join_the_state(self) -> None:
        e = cs.Drive()
        self.assertEqual(e.add({"v_mph": 3}, 100.0), {"v_mph": 3})
        e.truck = cs.TruckReader()
        self.assertIsNone(e.add({}, 100.0)["truck"])  # asleep
        e.truck.heard({0x242: bytes.fromhex(self.DRIVE[0x242])}, 100.0)
        got = e.add({"truck": {"hv_soc_pct": 50, "v12": None}}, 100.5)["truck"]
        self.assertEqual((got["hv_soc_pct"], got["v12"]), (50, 15.2))


    # from recordings of backing up: something 4 steps from the right side, and nothing around
    BACK = {0x3AA: "50a2210000000000", 0x3AB: "00ff04f0400002ff", 0x3A6: "00400a8c00584000", 0x3A7: "00400a8c00584000"}

    def test_behind(self) -> None:
        t = cs.TruckReader()
        self.assertIsNone(t.behind(0.0))
        now = {a: bytes.fromhex(d) for a, d in self.BACK.items()}
        t.heard(now, 100.0)
        self.assertEqual(t.behind(100.5), {"near": [15, 15, 4, 15], "cross": ""})
        self.assertIsNone(t.behind(102.0))  # old
        bit = lambda d, start: (int.from_bytes(d, "big") | 1 << (63 - (start // 8 * 8 + 7 - start % 8))).to_bytes(8, "big")
        t.heard({0x3A6: bit(now[0x3A6], 8)}, 100.6)
        self.assertEqual(t.behind(100.7)["cross"], "L")
        t.heard({0x3A6: now[0x3A6], 0x3A7: bit(now[0x3A7], 28)}, 100.8)
        self.assertEqual(t.behind(100.9)["cross"], "R")
        t.heard({0x3A7: bit(now[0x3A7], 24)}, 100.9)  # blocked: it isn't watching
        self.assertEqual(t.behind(101.0), {"near": [15, 15, 4, 15], "cross": None})
        t.heard({0x3AB: bit(now[0x3AB], 39)}, 101.0)  # broken: that is not "nothing there"
        self.assertIsNone(t.behind(101.1))


def road(name: str, pts: list, lanes: int = 0, one_way: bool = False, limit: int = 0, ref: str = "") -> dict:
    return {"name": name, "ref": ref, "lanes": lanes, "one_way": one_way, "limit": limit, "pts": [tuple(map(float, p)) for p in pts]}


class TestMap(unittest.TestCase):
    """A small town: Main Street runs north, Oak Street crosses it, Elm Road leaves it to the right."""

    TOWN = [road("Main Street", [(0, -300), (0, 0), (0, 200)], 2, limit=45), road("Main Street", [(0, 200), (0, 900)], 4),
            road("Oak Street", [(-200, 0), (0, 0), (200, 0)]), road("Elm Road", [(0, 200), (150, 220)]),
            road("Lake Freeway", [(40, -300), (40, 900)], 5, True, 70, "I 10"), road("Lake Freeway", [(60, 900), (60, -300)], 5, True, 70, "I 10")]

    def test_names(self) -> None:
        self.assertEqual([cm.called(*x) for x in (("South Lake Shore Freeway", "I 10"), ("East 4th Street", ""), ("North Street", ""), ("", "H 1"), ("", ""))],
                         ["I-10", "E 4th St", "North St", "H 1", ""])

    def test_finds_your_road_and_what_crosses_it(self) -> None:
        r = cm.Roads(self.TOWN)
        m = r.match((3.0, -100.0), 2.0)
        self.assertEqual((r.roads[m[0]]["name"], m[2]), ("Main Street", True))
        pts, own, nodes = r.ahead(m, 750.0)
        self.assertEqual([p[1] for p in pts][-1], 900.0)  # on over the join of its two pieces
        self.assertEqual(r.streets(pts, own, nodes), [{"in_m": 100, "side": "LR", "name": "Oak St"}])
        self.assertEqual(r.streets(pts, own, nodes, 400)[1], {"in_m": 300, "side": "R", "name": "Elm Rd"})
        self.assertFalse(r.match((3.0, -100.0), 180.0)[2])  # the other way
        self.assertIsNone(r.match((3.0, -100.0), 90.0))
        self.assertEqual(r.match((50.0, 100.0), 181.0)[0], 5)  # the half of a freeway that runs your way
        self.assertEqual(r.match((50.0, 100.0), 1.0)[0], 4)

    def test_curves(self) -> None:
        bend = [(0.0, float(y)) for y in range(0, 301, 50)] + [(80 - 80 * math.cos(a / 10), 300 + 80 * math.sin(a / 10)) for a in range(1, 16)] + [(300.0, 380.0)]
        c = cm.curve_ahead(bend, [0] * len(bend), 50.0)
        self.assertEqual((c["side"], c["mph"]), ("R", 30))
        self.assertAlmostEqual(c["in_m"], 285, delta=30)
        self.assertIsNone(cm.curve_ahead(bend, [0] * len(bend), 20.0))  # slow enough already
        self.assertIsNone(cm.curve_ahead([(0.0, 0.0), (0.0, 600.0)], [0], 70.0))
        corner = [(0.0, 0.0), (0.0, 200.0), (300.0, 200.0)]
        self.assertIsNone(cm.curve_ahead(corner, [0, 1], 50.0))  # a corner into another road: you may not take it

    def test_tracker(self) -> None:
        t = cm.Tracker(lambda lat, lon: cm.Roads([]))
        at = lambda x, y: (42.0 + y / cm.LAT_M, -83.0 + x / (cm.LON_M * math.cos(math.radians(42.0))))
        t.roads, t.origin = cm.Roads(self.TOWN), (42.0, -83.0)
        out = t.step(*at(2, -150), 0.0, 20.0)
        self.assertEqual((out["road"], out["lanes"], out["one_way"], out["big"]), ("Main St", 2, False, False))
        self.assertEqual(out["streets"][0], {"in_m": 150, "side": "LR", "name": "Oak St"})
        lat, lon = at(2, -150)
        self.assertEqual(out["here"], {"lat": round(lat, 6), "lon": round(lon, 6), "head": 0.0})
        self.assertLess(math.dist(out["way"][0], (-2, 0)), 0.2)  # from the middle of the road beside it, and on along it
        self.assertGreater(out["way"][-1][1], 150)
        self.assertLess(len(json.dumps(out)), 8000)
        out = t.step(*at(2, -150), 90.0, 0.2)  # stopped: the heading stays
        self.assertEqual((out["road"], out["here"]["head"]), ("Main St", 0.0))
        self.assertEqual([t.step(*at(39, -100 + n), 0.0, 30.0)["road"] for n in range(4)], ["Main St", "I-10", "I-10", "I-10"])
        out = t.step(*at(900, 900), 0.0, 30.0)  # out of the maps
        self.assertEqual((out["road"], out["lanes"], out["curve"], out["streets"]), ("", 0, None, []))
        self.assertEqual((out["way"], out["here"]["lat"]), ([], round(at(900, 900)[0], 6)))  # still where it is

    def test_server_hands_it_on(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "map.json")
            on = [False]
            m = cs.MapRunner(lambda: on[0], path, os.path.join(d, "off"), [sys.executable, "-c", "raise SystemExit(3)"])
            self.assertIsNone(m.latest(10.0))
            cm.write({"t": 10.0, "road": "Main St"}, path)
            self.assertEqual(m.latest(10.4), {"road": "Main St", "age_s": 0.4})
            self.assertIsNone(m.latest(20.0))
            pathlib.Path(path).write_text("{")
            self.assertIsNone(m.latest(10.4))
            m.step(0.0)
            self.assertIsNone(m.child)  # the truck is off
            on[0] = True
            m.step(1.0)
            m.child.wait(10)
            m.step(2.0); m.step(500.0)
            self.assertIsNone(m.child)  # no maps here: not again this drive
            on[0] = False; m.step(501.0); on[0] = True; m.step(502.0)
            self.assertIsNotNone(m.child)
            m.child.wait(10); m.stop()


class FakeParams:
    def __init__(self, **values: object) -> None:
        self.values, self.puts = dict(values), []
        self.caps = {"brand": "ford", "has_icbm": True, "torque_allowed": False}
        self.own: list = []

    def get(self, key: str) -> object:
        return self.values.get(key)

    def put(self, key: str, value: object) -> None:
        self.puts.append((key, value))
        self.values[key] = value

    def capabilities(self) -> dict:
        return self.caps

    def own_settings(self) -> list:
        return self.own


class AutoEcoSetting(unittest.TestCase):
    """The one setting that is a file of ours and not a param."""

    def setUp(self) -> None:
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        root = pathlib.Path(self.dir.name)
        self.on, self.program, self.daemon = root / "auto_eco.on", root / "auto_eco.py", root / "aicbm_daemon.py"
        self.program.write_text("class AutoEco:\n")
        self.daemon.write_text('AUTO_ECO = "x"\n')
        for name, value in (("AUTO_ECO_ON", str(self.on)), ("AUTO_ECO_NEEDS", (
                (str(self.program), b"class AutoEco"), (str(self.daemon), b"AUTO_ECO = ")))):
            p = mock.patch.object(cs, name, value)
            p.start()
            self.addCleanup(p.stop)
        self.params = cs.OpenpilotParams.__new__(cs.OpenpilotParams)  # without openpilot

    def test_the_switch_is_the_file(self) -> None:
        key = cs.AUTO_ECO["key"]
        self.assertFalse(self.params.get(key))
        for value in (True, True, False, False, True):
            self.params.put(key, value)
            self.assertEqual((self.params.get(key), self.on.exists()), (value, value))

    def test_only_offered_while_aicbm_runs_it(self) -> None:
        self.assertEqual(self.params.own_settings(), [cs.AUTO_ECO])
        self.daemon.write_text("a new version\n")
        self.assertEqual(self.params.own_settings(), [])
        self.daemon.unlink()
        self.assertEqual(self.params.own_settings(), [])

    def test_the_real_files_are_the_ones_it_looks_for(self) -> None:
        here = pathlib.Path(cs.__file__).parent
        self.assertIn("class AutoEco", (here / "auto_eco.py").read_text())
        self.assertIn("+AUTO_ECO = ", (here / "aicbm_link.patch").read_text())


OFFROAD, IDLE = {"type": "offroad_only"}, {"type": "not_engaged"}
AICBM_ON = {"type": "param", "key": "AicbmEnabled", "equals": True}
MENU = {
    "panels": [
        {"id": "cruise", "sections": [{"title": "Basics", "items": [
            {"key": "AicbmEnabled", "widget": "toggle", "title": "[BluePilot] Enable A-ICBM (Alpha)", "enablement": [IDLE]},
            {"key": "AicbmGapProfile", "widget": "multiple_button", "title": "Dynamic Gap Profile", "enablement": [AICBM_ON],
             "options": [{"value": 0, "label": "Close"}, {"value": 3, "label": "Custom"}]},
            {"key": "AicbmGapCity", "widget": "multiple_button", "title": "City Gap", "options": [{"value": 1, "label": "1 bar"}],
             "visibility": [{"type": "param", "key": "AicbmGapProfile", "equals": 3}]},
            {"key": "AicbmBrandNew", "widget": "toggle", "title": "Brand new"},
            {"key": "Icbm", "widget": "toggle", "title": "ICBM", "enablement": [OFFROAD]}]}]},
        {"id": "steering", "sections": [{"title": "Torque", "enablement": [{"type": "capability", "field": "torque_allowed", "equals": True}],
            "items": [{"key": "Torque", "widget": "toggle", "title": "Torque"}]},
            {"title": "Tuning", "items": [{"key": "Speed", "widget": "option", "title": "Speed", "min": 0.5, "max": 1.5, "step": 0.05,
             "unit": {"metric": "km/h", "imperial": "mph"}}]}]},
        {"id": "device", "sections": [{"title": "General", "items": [
            {"key": "OffroadMode", "widget": "toggle", "title": "Force Offroad Mode"},
            {"key": "AdbEnabled", "widget": "toggle", "title": "Enable ADB"},
            {"key": "Radar", "widget": "toggle", "title": "Disable Radar", "needs_onroad_cycle": True},
            {"key": "Delay", "widget": "toggle", "title": "Delay",
             "enablement": [{"type": "not", "condition": {"type": "param", "key": "Icbm", "equals": True}}]},
            {"key": "Odd", "widget": "toggle", "title": "Odd", "enablement": [{"type": "from_the_future"}]},
            {"key": "Lang", "widget": "info", "title": "Language"}]}]},
    ],
    "vehicle_settings": {"ford": {"items": [{"key": "Bar", "widget": "toggle", "title": "[Visuals] Bar (C3X)"}]},
                         "tesla": {"items": [{"key": "Horn", "widget": "toggle", "title": "Horn"}]}},
}


class TestSettings(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        (self.root / "menu.json").write_text(json.dumps(MENU), encoding="utf-8")
        (self.root / "pin").write_text("1234\n", encoding="utf-8")
        self.params = FakeParams(AicbmEnabled=True, AicbmGapProfile=0, Speed=1.0, Icbm=True)
        self.mode = "park"
        self.store = cs.SettingsStore(self.params, lambda: self.mode, str(self.root / "menu.json"), str(self.root / "fav.json"))

    def now(self) -> dict:
        v = self.store.values()
        return {it["key"]: x for it, x in zip(self.store.items, v["values"])}

    def set(self, key: str, value: object) -> tuple:
        self.store.menu()
        return self.store.set({"ver": self.store.ver, "key": key, "value": value})

    def test_auto_eco_is_on_aicbms_page(self) -> None:
        self.assertNotIn("CompanionAutoEco", [it["key"] for it in self.store.menu()["items"]])
        self.params.own = [cs.AUTO_ECO]
        store = cs.SettingsStore(self.params, lambda: "on", self.store.menu_path, self.store.favorites_path)
        menu = store.menu()
        n = [it["key"] for it in menu["items"]].index("CompanionAutoEco")
        self.assertIn({"name": "Drive mode", "items": [n]}, menu["sections"][0]["groups"])
        self.assertEqual(sum(n in g["items"] for s in menu["sections"] for g in s["groups"]), 1)
        self.assertEqual(store.set({"ver": menu["ver"], "key": "CompanionAutoEco", "value": True})[0], 200)
        self.assertEqual(store.values()["values"][n], [True, ""])

    def test_menu_puts_aicbm_first_and_only_this_truck(self) -> None:
        menu = self.store.menu()
        keys = [it["key"] for it in menu["items"]]
        page = [(g["name"], [keys[n] for n in g["items"]]) for g in menu["sections"][0]["groups"]]
        self.assertEqual(menu["sections"][0]["name"], "A-ICBM")
        self.assertEqual(page, [("Follow distance", ["AicbmGapProfile", "AicbmGapCity"]), ("Setup", ["AicbmEnabled", "AicbmBrandNew"])])
        self.assertIn("Bar", keys)
        self.assertNotIn("Horn", keys)
        self.assertNotIn("Lang", keys)
        self.assertEqual(menu["items"][keys.index("AicbmEnabled")]["name"], "Enable A-ICBM")
        self.assertFalse(any(k[0] == "_" for it in menu["items"] for k in it))
        self.assertEqual([s["name"] for s in menu["sections"]], ["A-ICBM", "Cruise", "Steering", "Truck", "Device"])

    def test_a_new_page_shows_up_by_itself(self) -> None:
        menu = json.loads(json.dumps(MENU))
        row = {"key": "Fresh", "widget": "toggle", "title": "Fresh"}
        menu["panels"] += [{"id": "brand_new", "label": "Brand New", "sections": [{"title": "Things", "items": [row]}]},
                           {"id": "private", "label": "Private", "remote_configurable": False, "sections": [{"title": "X", "items": [row]}]}]
        (self.root / "menu.json").write_text(json.dumps(menu), encoding="utf-8")
        sections = self.store.menu()["sections"]
        self.assertEqual([s["name"] for s in sections], ["A-ICBM", "Cruise", "Steering", "Truck", "Device", "Brand New"])
        self.assertEqual(sections[-1]["groups"], [{"name": "Things", "items": [len(self.store.items) - 1]}])

    def test_says_beforehand_what_locks_while_driving(self) -> None:
        def locks() -> dict:
            v = self.store.values()
            return {self.store.items[n]["key"]: why for why, ns in v["locks"].items() for n in ns}
        before = locks()
        self.assertEqual(before["Icbm"], "Park to change")
        self.assertEqual(before["AicbmEnabled"], "Turn openpilot off first")
        self.assertNotIn("Torque", before)  # locked already
        self.mode = "off"
        self.assertNotIn("Icbm", locks())
        self.mode = "on"
        self.assertEqual(locks(), {})
        for key, why in before.items():
            self.assertEqual(self.now()[key][1], why)

    def test_locks_follow_the_rules(self) -> None:
        self.assertEqual(self.now()["Icbm"], [True, ""])
        self.assertIsNone(self.now()["AicbmGapCity"])
        self.assertEqual(self.now()["Torque"][1], "Not for angle steering")
        self.assertEqual(self.now()["AdbEnabled"][1], "Only on the comma")
        self.assertEqual(self.now()["Odd"][1], "Only on the comma")
        self.assertEqual(self.now()["Delay"][1], "Turn ICBM off first")
        self.mode = "off"
        self.assertEqual(self.now()["Icbm"][1], "Park to change")
        self.assertEqual(self.now()["AicbmEnabled"][1], "")
        self.mode = "on"
        for key in ("AicbmEnabled", "Radar", "OffroadMode"):
            self.assertEqual(self.now()[key][1], "Turn openpilot off first")
            self.assertEqual(self.set(key, True), (409, {"error": "Turn openpilot off first"}))
        self.assertEqual(self.now()["AicbmGapProfile"], [0, ""])
        self.params.values["AicbmEnabled"] = False
        self.assertEqual(self.now()["AicbmGapProfile"][1], "Needs A-ICBM on")
        self.assertEqual(self.set("AicbmGapProfile", 1)[0], 409)
        for key in ("AdbEnabled", "Odd", "Torque"):
            self.mode = "park"
            self.assertEqual(self.set(key, True)[0], 409)
        self.assertEqual(self.params.puts, [])

    def test_only_values_of_the_setting(self) -> None:
        for key, value in (("AicbmGapProfile", 2), ("AicbmGapProfile", -1), ("AicbmGapProfile", True), ("AicbmGapProfile", 0.5), ("Icbm", 1),
                           ("Icbm", None), ("Speed", 1.6), ("Speed", 0.4), ("Speed", 1.02), ("Speed", "1"), ("Speed", float("nan"))):
            self.assertEqual(self.set(key, value), (409, {"error": "not a value for this setting"}), (key, value))
        self.assertEqual(self.set("AicbmGapCity", 0)[0], 409)  # hidden
        self.assertEqual(self.set("GithubSshKeys", "x")[0], 400)
        self.assertEqual(self.store.set({"ver": "old", "key": "Icbm", "value": False})[0], 409)
        self.assertEqual(self.params.puts, [])
        code, out = self.set("AicbmGapProfile", 1)
        self.assertEqual((code, self.params.values["AicbmGapProfile"]), (200, 3))
        self.assertEqual(self.now()["AicbmGapCity"], [-1, ""])
        self.assertEqual(self.set("Speed", 1.0500001)[0], 200)
        self.assertEqual(self.params.values["Speed"], 1.05)
        self.assertEqual(self.params.values["ParamsVersion"], 2)

    def test_restart_only_while_driving(self) -> None:
        self.assertEqual(self.set("Radar", True)[0], 200)
        self.assertNotIn("OnroadCycleRequested", self.params.values)
        self.mode = "off"
        self.assertEqual(self.set("Radar", False)[0], 200)
        self.assertIs(self.params.values["OnroadCycleRequested"], True)

    def test_favorites_are_kept(self) -> None:
        self.assertEqual(self.store.values()["favorites"], ["AicbmGapProfile"])
        self.assertEqual(self.store.set({"favorites": ["Icbm", "Speed", "Icbm"]})[0], 200)
        self.assertEqual(self.store.values()["favorites"], ["Icbm", "Speed"])
        for bad in (["Icbm"] * 7, ["nope"], "Icbm", [["Icbm"]]):
            self.assertEqual(self.store.set({"favorites": bad})[0], 400)
        (self.root / "fav.json").write_text("{broken", encoding="utf-8")
        self.assertEqual(self.store.values()["favorites"], ["AicbmGapProfile"])

    def test_before_and_after_the_rename(self) -> None:
        (self.root / "fav.json").write_text(json.dumps(["AcbmGapProfile", "AicbmGapProfile", "Speed", "AcbmGone"]), encoding="utf-8")
        self.assertEqual(self.store.values()["favorites"], ["AicbmGapProfile", "Speed"])
        old = self.root / "old.json"
        old.write_text(json.dumps(MENU).replace("Aicbm", "Acbm"), encoding="utf-8")
        store = cs.SettingsStore(self.params, lambda: "park", str(old), str(self.root / "fav.json"))
        self.assertEqual(store.menu()["sections"][0]["name"], "ACBM")
        self.assertEqual([g["name"] for g in store.menu()["sections"][0]["groups"]], ["Follow distance", "Setup"])
        self.assertEqual(store.values()["favorites"], ["AcbmGapProfile", "Speed"])

    def test_unknown_mode_counts_as_engaged(self) -> None:
        path = self.root / "IsOffroad"
        drive = SimpleNamespace(engaged=False, engaged_t=time.monotonic())
        self.assertEqual(cs.read_mode(drive, str(path)), "on")
        path.write_text("0", encoding="utf-8")
        self.assertEqual(cs.read_mode(drive, str(path)), "off")
        self.assertEqual(cs.read_mode(None, str(path)), "on")
        drive.engaged_t -= 5
        self.assertEqual(cs.read_mode(drive, str(path)), "on")
        path.write_text("1", encoding="utf-8")
        self.assertEqual(cs.read_mode(drive, str(path)), "park")

    def test_http(self) -> None:
        gate = cs.ControlGate(str(self.root / "ctl"), str(self.root / "pin"))
        srv = cs.make_server("127.0.0.1", 0, cs.make_handler(str(self.root / "state"), gate=gate, settings=self.store))
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        base = f"http://127.0.0.1:{srv.server_address[1]}"

        def ask(path: str, body: dict | None = None) -> tuple:
            data = None if body is None else json.dumps(body).encode()
            try:
                with urllib.request.urlopen(urllib.request.Request(base + path, data=data), timeout=3) as r:
                    return r.status, r.read().decode()
            except urllib.error.HTTPError as exc:
                return exc.code, exc.read().decode()

        menu = json.loads(ask("/settings")[1])
        head = {"ver": menu["ver"], "key": "Icbm", "value": False}
        self.assertEqual(ask("/settings", {**head, "pin": "9"})[0], 403)
        self.assertEqual(self.params.puts, [])
        code, text = ask("/settings", {**head, "pin": "1234"})
        values = json.loads(text)
        self.assertEqual((code, values["ver"], values["mode"], values["favorites"]), (200, menu["ver"], "park", ["AicbmGapProfile"]))
        self.assertEqual(len(values["values"]), len(menu["items"]))
        self.assertIs(self.params.values["Icbm"], False)
        self.assertEqual(text, ask("/settings/values")[1])
        (self.root / "menu.json").unlink()
        self.assertEqual(ask("/settings/values")[0], 503)

    def test_wrong_pins_lock_settings_and_control_together(self) -> None:
        gate = cs.ControlGate(str(self.root / "ctl"), str(self.root / "pin"))
        for _ in range(cs.PIN_MAX_FAILS):
            gate.authorize(b'{"pin":"0"}')
        self.assertEqual(gate.authorize(b'{"pin":"1234"}')[1][0], 429)
        self.assertEqual(gate.handle(b'{"pin":"1234","paused":true}')[0], 429)


if __name__ == "__main__":
    unittest.main()
