#!/usr/bin/env python3
"""What the screen shows and BluePilot itself doesn't know: A-ICBM, the truck's gauges, the map, and the settings.

Runs on the comma completely outside openpilot's git tree (/data/companion/). The screen's Bluetooth add-on
(../bp_rfcomm_bridge.py) asks here and takes the drive itself from BluePilot's own reader.
  - HTTP :8099
      GET  /state   -> {"state": <A-ICBM's live state or null>, "age_s", "stale_s", "control_ok"}, with `truck`,
                       `behind` and `map` added
      POST /control -> PIN-checked {"pin", "paused"?, "features"?, "cruise_mph"?} -> 202 {"seq"}
                       Writes atomic request file polled by A-ICBM (--control).
      GET  /settings        -> openpilot's settings menu, as sunnylink shows it for this truck (see SettingsStore)
      GET  /settings/values -> what each one is now, and why it can't be changed right now
      POST /settings        -> PIN-checked {"pin", "ver", "key", "value"} or {"pin", "favorites": [key, ...]}

Zero CAN TX, zero edits to /data/openpilot. POST /settings is the only thing that writes openpilot's params, by
sunnylink's own rules for what may change and when.

Host bench test (no cereal):
  python3 companion_server.py --state /tmp/state.json --no-cereal
"""

from __future__ import annotations

import argparse
import hashlib
import hmac
import http.server
import json
import math
import os
import re
import socket
import subprocess
import sys
import threading
import time
from typing import Any

STALE_S = 2.0
ENGAGED_STALE_S = 1.0
MS_TO_MPH = 2.2369362920544
CRUISE_MPH_MIN = 20
CRUISE_MPH_MAX = 85
AUTOSPEED_OFFSET_MIN = -5
AUTOSPEED_OFFSET_MAX = 15

# Must match FEATURES in aicbm_link.py.
CONTROL_FEATURES = (
    "leadPrebrake",
    "antiSurge",
    "vtsc",
    "mtsc",
    "autospeed",
    "sla",
    "alphaHint",
    "autoResume",
    "savedRestore",
    "dynamicGap",
)
MAX_BODY = 4096
MAX_FAVORITES = 6
SETTINGS_MENU = "/data/openpilot/openpilot/sunnypilot/sunnylink/settings_ui.json"
# What sunnylink never changes from afar (BLOCKED_PARAMS in sunnylinkd.py).
SETTINGS_BLOCKED = frozenset({
    "AdbEnabled", "CompletedSunnylinkConsentVersion", "CompletedTrainingVersion", "GithubUsername", "GithubSshKeys",
    "HasAcceptedTerms", "HasAcceptedTermsSP", "OnroadCycleRequested", "ParamsVersion",
})
# The first page: what the home page does not have comes first, and what it has comes last. The names are those of
# BluePilot 8; before that A-ICBM was ACBM, and its settings started with Acbm.
AICBM_PAGE = (
    ("Slowing for a car ahead", ("AicbmPrebrakeFeel", "AicbmLeadPrebrake")),
    ("Slowing for curves", ("AicbmCurveFeel", "SmartCruiseControlVision", "SmartCruiseControlMap")),
    ("Follow distance", ("AicbmGapProfile", "AicbmGapCity", "AicbmGapSuburban", "AicbmGapHighway", "AicbmGapRain",
                         "AicbmDynamicGap")),
    ("Getting back to speed", ("AicbmAntiSurgePace", "AicbmAntiSurge", "AicbmAutoResume", "AicbmSavedRestore")),
    ("Auto Speed", ("AicbmAutospeedModel", "AicbmAutospeed", "AicbmAutospeedOffset")),
    ("Drive mode", ("CompanionAutoEco",)),
    ("Setup", ("SpeedLimitPolicy", "AicbmEnabled", "IntelligentCruiseButtonManagement", "AicbmTransport", "AicbmDebug")),
)
# Our own setting, among A-ICBM's: not a param but a file that auto_eco.py looks for when the truck starts. It is only
# offered while A-ICBM runs that (aicbm_link.patch), which a BluePilot update takes out.
AUTO_ECO = {"key": "CompanionAutoEco", "widget": "toggle", "title": "Eco after every start",
            "description": "Presses the drive mode button once the truck has started, until it says Eco. Only from Normal, and "
                           "only with sunnypilot on. A mode you pick yourself stays. Counts from the next start."}
AUTO_ECO_ON = "/data/companion/auto_eco.on"
AUTO_ECO_NEEDS = (("/data/companion/auto_eco.py", b"class AutoEco"),
                  ("/data/openpilot/bluepilot/aicbm/aicbm_daemon.py", b"AUTO_ECO = "))
FIRST_FAVORITES = ("AicbmPrebrakeFeel", "AicbmCurveFeel", "AicbmGapProfile", "AicbmGapRain", "AicbmAntiSurgePace",
                   "SpeedLimitPolicy")
SETTINGS_PAGES = (("cruise", "Cruise"), ("steering", "Steering"), ("vehicle", "Truck"), ("visuals", "Visuals"),
                  ("display", "Display"), ("models", "Model"), ("toggles", "General"), ("device", "Device"),
                  ("software", "Software"), ("developer", "Developer"))
SETTING_NAMES = {
    "Mads": "Enable MADS",
    "IntelligentCruiseButtonManagement": "ICBM cruise buttons",
    "NeuralNetworkLateralControl": "Neural Network Steering",
    "SmartCruiseControlVision": "Vision curve slowdown",
    "SmartCruiseControlMap": "Map curve slowdown",
}
PIN_MAX_FAILS = 5

# The truck's own messages on the comma's bus 0, for `truck` in the state. The hybrid
# battery, the tires and the coolant are not on this bus: only A-ICBM's adapter hears those.
TRUCK_BUS = 0
TRUCK_ADDRS = frozenset({0x077, 0x07D, 0x084, 0x165, 0x167, 0x178, 0x202, 0x204, 0x217, 0x242, 0x263, 0x35E, 0x3B3, 0x420, 0x430, 0x434})
HS2_ADDRS = frozenset({0x07B, 0x156, 0x24C, 0x3B5})  # only on A-ICBM's USB adapter: aicbm_link.py hands them on
DRIVE_MODES = {0: "Normal", 1: "Sport", 3: "Tow/Haul", 5: "Slippery", 6: "Eco"}
TRUCK_STALE_S = 5.0  # the slowest one, 0x35E, comes at 1 Hz
BEHIND_BUSES = (0, 2)  # the parking and side sensors come from the camera's side
BEHIND_ADDRS = frozenset({0x3A6, 0x3A7, 0x3AA, 0x3AB})
BEHIND_STALE_S = 1.5  # they come at 5 Hz
TRUCK_TIRE_M = 0.35  # rolling radius, to turn wheel torque into power
PIN_LOCK_S = 60.0


def _r(x: Any, nd: int = 1) -> float | None:
    if x is None:
        return None
    try:
        xf = float(x)
    except (TypeError, ValueError):
        return None
    return round(xf, nd) if math.isfinite(xf) else None


class Drive:
    """Whether openpilot drives or steers right now, and A-ICBM's state with the truck's readings and the map added."""

    def __init__(self) -> None:
        self.truck: TruckReader | None = None
        self.map: MapRunner | None = None
        self.engaged, self.engaged_t = True, -1e9  # for SettingsStore, and when that was seen
        self._stop = threading.Event()

    def start(self) -> bool:
        """False if cereal is unavailable."""
        if "/data/openpilot" not in sys.path:
            sys.path[:0] = ["/data/openpilot", "/data/openpilot/openpilot"]
        try:
            import cereal.messaging as messaging  # noqa: F401
        except Exception as exc:  # noqa: BLE001
            print(f"[companion-srv] cereal unavailable ({exc}); only A-ICBM's own state", flush=True)
            return False
        threading.Thread(target=self._run, name="engaged", daemon=True).start()
        return True

    def stop(self) -> None:
        self._stop.set()

    def _run(self) -> None:
        import cereal.messaging as messaging

        sm = messaging.SubMaster(["selfdriveState", "selfdriveStateSP"])
        while not self._stop.wait(0.1):
            sm.update(0)
            self.engaged = bool(sm["selfdriveState"].enabled or sm["selfdriveStateSP"].mads.enabled)
            self.engaged_t = time.monotonic()

    def add(self, state: dict[str, Any], now: float | None = None) -> dict[str, Any]:
        t = time.monotonic() if now is None else now
        out = dict(state)
        if self.truck is not None:
            # What the daemon sends itself wins; it has an adapter on another bus.
            self.truck.heard_hs2(out.pop("hs2", None), t)
            ours, theirs = self.truck.readings(t), out.get("truck") or {}
            out["truck"] = {**(ours or {}), **{k: v for k, v in theirs.items() if v is not None}} or None
            out["behind"] = self.truck.behind(t)
        if self.map is not None:
            out["map"] = self.map.latest(t)
        return out


def is_onroad(offroad_path: str = "/data/params/d/IsOffroad") -> bool:
    try:
        with open(offroad_path, "rb") as fp:
            return fp.read().strip() == b"0"
    except OSError:
        return False


class MapRunner:
    """Keeps companion_map.py running while the truck is on, and hands on what it wrote.

    It is a program of its own: reading a city's map takes half a second, and that must not hold up anything here.
    """

    def __init__(self, onroad: Any, path: str = "/dev/shm/companion_map.json", disabled: str = "/data/companion_map.disabled",
                 command: list[str] | None = None):
        self.onroad, self.path, self.disabled = onroad, path, disabled
        self.command = command or [sys.executable, "-u", os.path.join(os.path.dirname(os.path.abspath(__file__)), "companion_map.py")]
        self.child: subprocess.Popen[bytes] | None = None
        self.again = -1e9  # no new start before this
        self._stop = threading.Event()

    def start(self) -> None:
        threading.Thread(target=self._run, name="map", daemon=True).start()

    def _run(self) -> None:
        while not self._stop.wait(1.0):
            self.step(time.monotonic())

    def step(self, now: float) -> None:
        want = bool(self.onroad()) and not os.path.exists(self.disabled)
        if self.child is not None and self.child.poll() is not None:
            nothing = self.child.returncode == 3  # no maps or no GPS: look again on the next drive
            self.child, self.again = None, 1e18 if nothing else now + 10
        if not want:
            self.again = -1e9
            if self.child is not None:
                self.child.terminate()
        elif self.child is None and now >= self.again:
            try:
                self.child = subprocess.Popen(self.command)
            except OSError as exc:
                self.again = now + 60
                print(f"[companion-srv] map unavailable ({exc})", flush=True)

    def stop(self) -> None:
        self._stop.set()
        if self.child is not None:
            self.child.terminate()

    def latest(self, now: float) -> dict[str, Any] | None:
        try:
            with open(self.path, encoding="utf-8") as fp:
                got = json.load(fp)
            age = now - float(got.pop("t"))
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            return None
        return {**got, "age_s": round(age, 1)} if -0.5 < age < 3 else None


class TruckReader:
    """The truck's own readings from the comma's CAN messages, for the screens only. Read-only; it sends nothing."""

    HZ = 10.0

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._raw: dict[int, tuple[float, bytes]] = {}  # the newest message of each, not decoded yet
        self._stop = threading.Event()

    def start(self) -> None:
        threading.Thread(target=self._run, name="truck", daemon=True).start()

    def stop(self) -> None:
        self._stop.set()

    def _run(self) -> None:
        try:
            import cereal.messaging as messaging
            from cereal import log

            sock = messaging.sub_sock("can", conflate=False)
            while not self._stop.wait(1.0 / self.HZ):
                new: dict[int, bytes] = {}
                for raw in messaging.drain_sock_raw(sock):
                    with log.Event.from_bytes(raw) as msg:
                        for c in msg.can:
                            if (c.address in TRUCK_ADDRS and c.src == TRUCK_BUS) or (c.address in BEHIND_ADDRS and c.src in BEHIND_BUSES):
                                new[c.address] = bytes(c.dat)
                self.heard(new, time.monotonic())
        except Exception as exc:  # noqa: BLE001
            print(f"[companion-srv] truck readings stopped ({type(exc).__name__}: {exc})", flush=True)

    def heard(self, new: dict[int, bytes], now: float) -> None:
        with self._lock:
            self._raw.update({a: (now, d) for a, d in new.items()})

    def heard_hs2(self, messages: Any, now: float) -> None:
        """What A-ICBM's adapter heard, as {"3B5": "00d2..."}; it leaves out what is old itself."""
        new: dict[int, bytes] = {}
        for name, data in (messages.items() if isinstance(messages, dict) else ()):
            try:
                addr, raw = int(name, 16), bytes.fromhex(data)
            except (TypeError, ValueError):
                continue
            if addr in HS2_ADDRS:
                new[addr] = raw
        self.heard(new, now)

    def behind(self, now: float) -> dict[str, Any] | None:
        """What the truck's own sensors say about backing up; None while they say nothing.

        near: left corner, left, right, right corner, each 1 (touching) to 14, 15 for nothing there. It counts down in
        steps that Ford doesn't give a distance for. None when the sensors are off, blocked or broken.
        cross: the sides that cross-traffic alert warns about, "L", "R" or both; None when it isn't watching.
        """
        with self._lock:
            raw = {a: d for a, (t, d) in self._raw.items() if a in BEHIND_ADDRS and now - t <= BEHIND_STALE_S and len(d) >= 8}

        def val(addr: int, start: int, length: int) -> int | None:
            shift = 64 - ((start // 8) * 8 + 7 - start % 8) - length
            return (int.from_bytes(raw[addr][:8], "big") >> shift) & ((1 << length) - 1) if addr in raw else None

        near: list[int] | None = [val(0x3AB, start, 4) for start in (11, 15, 19, 31)]
        working = val(0x3AB, 39, 2) == 1 and val(0x3AB, 7, 3) in (0, 2, 5) and val(0x3AA, 19, 4) in (1, 5, 6, 14)
        if not working or not all(near):
            near = None
        sides = {"L": 0x3A6, "R": 0x3A7}
        cross = None
        if all(val(a, 18, 3) == 2 and val(a, 25, 2) == 0 for a in sides.values()):  # on, and it can see
            cross = "".join(s for s, a in sides.items() if val(a, 8, 1) == 1 or val(a, 30, 3) in (1, 2, 3, 4))
        return {"near": near, "cross": cross} if near or cross is not None else None

    def readings(self, now: float) -> dict[str, Any] | None:
        """What can be read now; a reading that is old, missing or out of range (Ford's "no data") is None.
        None instead of all of it when there is nothing: the truck is asleep."""
        with self._lock:
            raw = dict(self._raw)

        def val(addr: int, start: int, length: int, scale: float, offset: float, lo: float, hi: float,
                nd: int = 1) -> float | None:
            t, data = raw.get(addr, (-1e9, b""))
            if now - t > TRUCK_STALE_S or len(data) < 8:
                return None
            # `start` is the DBC start bit of a big-endian (@0) signal. CAN FD messages go on after these 8 bytes.
            shift = 64 - ((start // 8) * 8 + 7 - start % 8) - length
            x = ((int.from_bytes(data[:8], "big") >> shift) & ((1 << length) - 1)) * scale + offset
            return round(x, nd or None) if lo <= x <= hi else None

        ms = val(0x202, 55, 16, 0.01 / 3.6, 0.0, 0.0, 80.0, 3)
        wheel_nm = val(0x167, 15, 16, 4.0, -131072.0, -20000.0, 20000.0, 0)
        brake_nm = val(0x07D, 27, 13, 4.0, 0.0, 0.0, 30000.0, 0)
        volts, amps = val(0x07B, 21, 12, 0.5, 0.0, 50.0, 450.0), val(0x07B, 7, 18, 0.05, -6553.52, -1000.0, 1000.0)
        tires = {name: val(0x3B5, start, 16, 1.0, 0.0, 1.0, 700.0, 0) for name, start in (("lf", 7), ("rf", 23), ("lr", 55), ("rr", 39))}
        wheels = [val(0x217, start, 15, 0.01, 0.0, 0.0, 300.0, 2) for start in (6, 22, 38, 54)]
        mode, pedal = val(0x420, 31, 5, 1.0, 0.0, 0.0, 31.0, 0), val(0x165, 5, 2, 1.0, 0.0, 1.0, 2.0, 0)
        # one bit each, 1 is open
        opened = {"tailgate": (0, 58), "hood": (59,), "driver": (61,), "passenger": (60,), "rear_left": (48,), "rear_right": (49,)}
        doors = {name: [val(0x3B3, bit, 1, 1.0, 0.0, 0.0, 1.0, 0) for bit in bits] for name, bits in opened.items()}
        out: dict[str, Any] = {
            "rpm": val(0x204, 28, 13, 2.0, 0.0, 0.0, 9000.0, 0),
            "fuel_pct": val(0x434, 1, 10, 0.108696, -5.217408, -2.0, 105.0),
            "v12": val(0x242, 39, 8, 0.0625, 0.0, 5.0, 15.8),
            "outside_c": val(0x178, 33, 10, 0.25, -128.0, -50.0, 70.0),
            "cabin_c": val(0x35E, 39, 8, 0.5, -57.0, -50.0, 69.0),
            "wheel_kw": round(wheel_nm * ms / TRUCK_TIRE_M / 1000.0, 1) if wheel_nm is not None and ms is not None else None,
            "brake_kw": round((brake_nm if brake_nm > 50 else 0) * ms / TRUCK_TIRE_M / 1000.0, 1)
                        if brake_nm is not None and ms is not None else None,
            "open": [n for n, bits in doors.items() if any(bits)] if doors["hood"] != [None] else None,
            # speeding up and to the left are positive, in m/s2
            "accel": val(0x077, 49, 10, 0.035, -17.9, -17.8, 17.8, 2),
            "accel_left": val(0x077, 43, 10, 0.035, -17.9, -17.8, 17.8, 2),
            "pedal_pct": val(0x204, 1, 10, 0.1, 0.0, 0.0, 100.0),
            "brake_pedal": None if pedal is None else pedal == 2,
            "brake_nm": brake_nm,
            "awd_nm": val(0x263, 15, 12, 1.0, 0.0, 0.0, 4093.0, 0),  # how hard the rear wheels are coupled in
            "mode": None if mode is None else DRIVE_MODES.get(mode),
            "wheels": wheels if None not in wheels else None,  # how fast they turn, rad/s: left and right in front, then behind
            "odo_km": val(0x430, 15, 24, 1.0, 0.0, 1.0, 16777000.0, 0),
            "clock": [val(0x084, 55, 8, 1.0, 0.0, 0.0, 23.0, 0), val(0x084, 39, 8, 1.0, 0.0, 0.0, 59.0, 0)],  # as on its dash
            "hv_soc_pct": val(0x24C, 29, 14, 0.01, 0.0, 0.0, 100.0),
            "hv_kw": round(volts * amps / 1000.0, 1) if volts is not None and amps is not None else None,
            "coolant_c": val(0x156, 7, 8, 1.0, -60.0, -50.0, 150.0, 0),
            "tires_kpa": tires if any(v is not None for v in tires.values()) else None,
        }
        if None in out["clock"]:
            out["clock"] = None
        return out if any(v is not None for v in out.values()) else None


def read_state(path: str, drive: Drive | None = None) -> dict[str, Any]:
    """Return {"state": dict|None, "age_s": float, "stale_s": float}; never raises."""
    try:
        st = os.stat(path)
        with open(path, encoding="utf-8") as fp:
            state = json.load(fp)
        age = max(0.0, time.time() - st.st_mtime)
    except (OSError, ValueError):
        state, age = None, 1e9
    if drive is not None and isinstance(state, dict):
        state = drive.add(state)
    return {"state": state, "age_s": round(age, 2), "stale_s": STALE_S}


class ControlGate:
    """PIN check, lockout, validation, and atomic request writing for POST /control."""

    def __init__(self, control_path: str, pin_path: str):
        self.control_path = control_path
        self.pin_path = pin_path
        self.fails = 0
        self.locked_until = 0.0
        self.seq = 0
        self.lock = threading.Lock()

    def _pin(self) -> str | None:
        try:
            with open(self.pin_path, encoding="utf-8") as fp:
                pin = fp.read().strip()
            return pin or None
        except OSError:
            return None

    def authorize(self, body: bytes) -> tuple[dict[str, Any] | None, tuple[int, dict[str, Any]]]:
        """The request, if its PIN is right; else None and what to answer. Call with the lock held."""
        now = time.monotonic()
        if now < self.locked_until:
            return None, (429, {"error": f"locked for {self.locked_until - now:.0f} s after wrong PINs"})
        pin = self._pin()
        if pin is None:
            return None, (403, {"error": "control is off on this device (no PIN file)"})
        try:
            req = json.loads(body.decode("utf-8"))
            assert isinstance(req, dict)
        except Exception:  # noqa: BLE001
            return None, (400, {"error": "bad JSON"})
        if not hmac.compare_digest(str(req.get("pin", "")).encode(), pin.encode()):
            self.fails += 1
            if self.fails >= PIN_MAX_FAILS:
                self.fails = 0
                self.locked_until = now + PIN_LOCK_S
            return None, (403, {"error": "wrong PIN"})
        self.fails = 0
        return req, (200, {})

    def handle(self, body: bytes) -> tuple[int, dict[str, Any]]:
        with self.lock:
            req, refusal = self.authorize(body)
            if req is None:
                return refusal

            out: dict[str, Any] = {}
            if "paused" in req:
                if not isinstance(req["paused"], bool):
                    return 400, {"error": "paused must be true or false"}
                out["paused"] = req["paused"]
            feats = req.get("features", {})
            if not isinstance(feats, dict) or any(
                k not in CONTROL_FEATURES or not isinstance(v, bool) for k, v in feats.items()
            ):
                return 400, {"error": "unknown feature or non-boolean value"}
            if feats:
                out["features"] = feats
            if "cruise_mph" in req:
                c = req["cruise_mph"]
                if not isinstance(c, int) or isinstance(c, bool) or not (CRUISE_MPH_MIN <= c <= CRUISE_MPH_MAX):
                    return 400, {"error": f"cruise_mph must be an integer {CRUISE_MPH_MIN}-{CRUISE_MPH_MAX}"}
                out["cruise_mph"] = c
            if "autospeed_offset_mph" in req:
                off = req["autospeed_offset_mph"]
                if not isinstance(off, int) or isinstance(off, bool) or not (
                    AUTOSPEED_OFFSET_MIN <= off <= AUTOSPEED_OFFSET_MAX
                ):
                    return 400, {
                        "error": f"autospeed_offset_mph must be an integer {AUTOSPEED_OFFSET_MIN} to {AUTOSPEED_OFFSET_MAX}"
                    }
                out["autospeed_offset_mph"] = off
            if not out:
                return 400, {"error": "nothing to change"}

            self.seq = max(self.seq + 1, int(time.time() * 1000))
            out["seq"] = self.seq
            tmp = f"{self.control_path}.tmp"
            try:
                with open(tmp, "w", encoding="utf-8") as fp:
                    json.dump(out, fp)
                os.replace(tmp, self.control_path)
            except OSError as exc:
                return 500, {"error": f"could not write request: {exc.strerror}"}
            return 202, {"seq": self.seq}


class OpenpilotParams:
    """openpilot's params with their types, and what this truck can do. Only imported on the comma."""

    def __init__(self) -> None:
        from openpilot.common.params import Params, ParamKeyType
        from openpilot.sunnypilot.sunnylink.capabilities import generate_capabilities

        self._params, self._types, self._caps = Params(), ParamKeyType, generate_capabilities

    def get(self, key: str) -> Any:
        if key == AUTO_ECO["key"]:
            return os.path.exists(AUTO_ECO_ON)
        return self._params.get(key, return_default=True)

    def put(self, key: str, value: Any) -> None:
        if key == AUTO_ECO["key"]:
            if value:
                open(AUTO_ECO_ON, "w").close()
            elif os.path.exists(AUTO_ECO_ON):
                os.remove(AUTO_ECO_ON)
            return
        kind = self._params.get_type(key)
        cast = {self._types.BOOL: bool, self._types.INT: int, self._types.FLOAT: float, self._types.STRING: str}[kind]
        self._params.put(key, cast(value), block=True)

    def capabilities(self) -> dict[str, Any]:
        return self._caps(self._params)

    def own_settings(self) -> list[dict[str, Any]]:
        """Settings of ours that work on this comma right now."""
        try:
            for path, has in AUTO_ECO_NEEDS:
                with open(path, "rb") as fp:
                    if has not in fp.read():
                        return []
        except OSError:
            return []
        return [AUTO_ECO]


class SettingsStore:
    """The settings sunnylink offers for this truck, by its own menu file and rules.

    The menu file comes with openpilot, so a new version's settings show up here by themselves. Every change is checked
    here again: a screen that is wrong or late cannot get past a rule.
    `mode` tells "park", "off" (driving, openpilot not engaged) or "on".
    """

    def __init__(self, params: Any, mode: Any, menu_path: str = SETTINGS_MENU, favorites_path: str | None = None):
        self.params, self.mode = params, mode
        self.menu_path, self.favorites_path = menu_path, favorites_path
        self.lock = threading.Lock()
        self._stamp: Any = None
        self._caps: dict[str, Any] = {}
        self._caps_t = -1e9
        self._metric = False
        self.items: list[dict[str, Any]] = []
        self.sections: list[dict[str, Any]] = []
        self.ver = ""

    # --- the menu ---

    @staticmethod
    def _plain(text: Any) -> str:
        return re.sub(r"\s+", " ", re.sub(r"<[^>]*>", " ", str(text or ""))).strip()

    @classmethod
    def _name(cls, raw: dict[str, Any]) -> str:
        if raw["key"] in SETTING_NAMES:
            return SETTING_NAMES[raw["key"]]
        title = re.sub(r"\[(?!TEST).*?\]\s*", "", cls._plain(raw["title"]))
        return re.sub(r"\s*\((Alpha|Beta|Angle|Curvature|C4|C3X|Ford ACC|ICBM|MADS|NNLC|UEM)\)", "", title)

    def _item(self, raw: dict[str, Any], enable: list, show: list) -> int | None:
        """Adds one setting; its place in `items`, or None for what is not a setting."""
        it: dict[str, Any] = {"key": raw["key"], "name": self._name(raw), "about": self._plain(raw.get("description"))}
        more = self._plain(raw.get("details"))
        if more:
            it["more"] = more
        options = raw.get("options")
        if raw["widget"] == "toggle":
            it["kind"] = "toggle"
        elif options:
            it["kind"] = "choice"
            it["options"] = [self._plain(o.get("label") if isinstance(o, dict) else o) for o in options]
            it["_values"] = [o.get("value") if isinstance(o, dict) else o for o in options]
        elif isinstance(raw.get("min"), (int, float)) and isinstance(raw.get("max"), (int, float)):
            unit = raw.get("unit") or ""
            it.update(kind="number", min=raw["min"], max=raw["max"], step=raw.get("step") or 1,
                      unit=unit.get("metric" if self._metric else "imperial", "") if isinstance(unit, dict)
                      else {"second": "s", "meters": "m"}.get(unit, unit))
        else:
            return None
        rules = enable + list(raw.get("enablement") or [])
        if raw.get("needs_onroad_cycle"):
            it["restarts"] = True
        if raw.get("needs_onroad_cycle") or raw["key"] == "OffroadMode":
            rules.append({"type": "not_engaged"})  # stricter than the file: this stops openpilot
        it["_enable"], it["_show"] = rules, show + list(raw.get("visibility") or [])
        self.items.append(it)
        return len(self.items) - 1

    def _rows(self, raws: Any, enable: list, show: list) -> list[int]:
        rows = []
        for raw in raws or []:
            if not isinstance(raw, dict) or "widget" not in raw or "key" not in raw or "title" not in raw:
                continue
            n = self._item(raw, enable, show)
            if n is not None:
                rows.append(n)
            rows += self._rows(raw.get("sub_items"), enable, show)
        return rows

    def load(self) -> None:
        """Reads the menu file, again when it or the truck changed. Raises when there is none."""
        now = time.monotonic()
        if now - self._caps_t > 5:
            self._caps, self._caps_t = self.params.capabilities(), now
        st = os.stat(self.menu_path)
        brand = str(self._caps.get("brand") or "")
        self._metric = bool(self._getter()("IsMetric"))
        stamp = (st.st_mtime_ns, st.st_size, brand, self._metric)
        if stamp == self._stamp:
            return
        with open(self.menu_path, encoding="utf-8") as fp:
            menu = json.load(fp)
        self.items, self.sections = [], []
        panels = {p.get("id"): p for p in menu.get("panels", [])}
        known = {page for page, _ in SETTINGS_PAGES}
        new = [(p["id"], self._plain(p.get("label")) or p["id"]) for p in menu.get("panels", [])
               if p.get("id") and p["id"] not in known and p.get("remote_configurable") is not False]
        for page, name in [*SETTINGS_PAGES, *new]:  # a page this does not know yet comes last, under its own name
            groups: list[dict[str, Any]] = []

            def group(title: str, rows: list[int], groups: list = groups) -> None:
                if rows and groups and groups[-1]["name"] == title:
                    groups[-1]["items"] += rows
                elif rows:
                    groups.append({"name": title, "items": rows})

            if page == "vehicle":
                for raw in (menu.get("vehicle_settings", {}).get(brand) or {}).get("items", []):
                    tag = re.match(r"\[(.*?)\]", str(raw.get("title", "")))
                    title = {"Lateral Tuning": "Steering tuning", "Longitudinal Tuning": "Speed tuning",
                             "Audio": "Sounds"}.get(tag[1], tag[1]) if tag else "Truck"
                    for how in ("Angle", "Curvature"):
                        if f"({how})" in str(raw.get("title")):
                            title += f", {how.lower()} mode"
                    rows = self._rows([raw], [], [])
                    same = next((g for g in groups if g["name"] == title), None)
                    if same:
                        same["items"] += rows
                    else:
                        group(title, rows)
            else:
                for s in panels.get(page, {}).get("sections", []):
                    title = self._plain(s.get("title")) or name
                    enable, show = list(s.get("enablement") or []), list(s.get("visibility") or [])
                    group(title, self._rows(s.get("items"), enable, show))
                    for q in s.get("sub_panels") or []:
                        group(title, self._rows(q.get("items"), enable + list(q.get("enablement") or []),
                                                show + list(q.get("visibility") or [])))
            if groups:
                self.sections.append({"name": name, "groups": groups})
        self._rows(self.params.own_settings(), [], [])
        self._aicbm_page()
        text = json.dumps([self.items, self.sections], sort_keys=True)
        self.ver = hashlib.sha256(text.encode()).hexdigest()[:8]
        self._stamp = stamp

    def _aicbm_page(self) -> None:
        """A-ICBM's settings get the first page; one that AICBM_PAGE does not know yet joins
        the group with a setting its name starts with, or else Setup."""
        at = {it["key"]: n for n, it in reversed(list(enumerate(self.items)))}
        ours = ("Aicbm", "Acbm")
        listed = {self._key(k) for _, keys in AICBM_PAGE for k in keys}
        new: dict[str, list[str]] = {}
        for k in sorted((k for k in at if k.startswith(ours) and k not in listed), key=at.__getitem__):
            home = next((name for name, keys in AICBM_PAGE if any(k.startswith(self._key(o)) for o in keys)), "Setup")
            new.setdefault(home, []).append(k)
        groups = [{"name": name, "items": [at[k] for k in [*map(self._key, keys), *new.get(name, [])] if k in at]}
                  for name, keys in AICBM_PAGE]
        own = [k for k in at if k.startswith(ours)]
        if not own:
            return
        for s in self.sections:  # and are not on the page they came from
            for g in s["groups"]:
                g["items"] = [n for n in g["items"] if not self.items[n]["key"].startswith(ours)]
            s["groups"] = [g for g in s["groups"] if g["items"]]
        name = "A-ICBM" if own[0].startswith("Aicbm") else "ACBM"
        self.sections = [{"name": name, "groups": [g for g in groups if g["items"]]}] + [s for s in self.sections if s["groups"]]

    def _key(self, key: str) -> str:
        """The name this openpilot has for a setting of A-ICBM, whichever of its two names is given."""
        known = {it["key"] for it in self.items}
        other = re.sub(r"^Acbm", "Aicbm", key) if key.startswith("Acbm") else re.sub(r"^Aicbm", "Acbm", key)
        return other if key not in known and other in known else key

    # --- the rules ---

    def _title(self, key: str) -> str:
        name = next((it["name"] for it in self.items if it["key"] == key), key)
        return re.sub(r"^Enable ", "", name)

    def _refuses(self, rule: Any, mode: str, get: Any) -> str:
        """"" when the rule allows it, else why not. A rule this does not know refuses."""
        kind = rule.get("type")
        if kind == "offroad_only":
            return "" if mode == "park" else "Park to change"
        if kind == "not_engaged":
            return "Turn openpilot off first" if mode == "on" else ""
        if kind == "capability":
            if self._caps.get(rule["field"]) == rule["equals"]:
                return ""
            return {"has_longitudinal_control": "openpilot has no gas or brakes here",
                    "torque_allowed": "Not for angle steering"}.get(rule["field"], "Not on this truck")
        if kind == "param":
            have, want = get(rule["key"]), rule["equals"]
            if (bool(have) == want) if isinstance(want, bool) else have == want:
                return ""
            name = self._title(rule["key"])
            return f"Needs {name} on" if want is True else f"Turn {name} off first" if want is False else f"Needs another {name}"
        if kind == "param_compare":
            have, want = get(rule["key"]), rule["value"]
            try:
                ok = {">": have > want, ">=": have >= want, "<": have < want, "<=": have <= want,
                      "==": have == want, "!=": have != want}[rule["op"]]
            except (KeyError, TypeError):
                ok = False
            return "" if ok else f"Needs another {self._title(rule['key'])}"
        if kind == "not":
            inner = rule["condition"]
            if inner.get("type") == "param" and isinstance(inner["equals"], bool):
                return self._refuses({**inner, "equals": not inner["equals"]}, mode, get)
            return "" if self._refuses(inner, mode, get) else "Not available now"
        if kind == "any":
            told = [self._refuses(r, mode, get) for r in rule["conditions"]]
            return "" if "" in told or not told else told[0]
        if kind == "all":
            return next((w for w in (self._refuses(r, mode, get) for r in rule["conditions"]) if w), "")
        return "Only on the comma"

    def _why(self, it: dict[str, Any], mode: str, get: Any) -> str:
        if it["key"] in SETTINGS_BLOCKED:
            return "Only on the comma"
        return next((w for w in (self._refuses(r, mode, get) for r in it["_enable"]) if w), "")

    def _getter(self) -> Any:
        seen: dict[str, Any] = {}

        def get(key: str) -> Any:
            if key not in seen:
                try:
                    seen[key] = self.params.get(key)
                except Exception:  # noqa: BLE001  (a menu newer than the params)
                    seen[key] = None
            return seen[key]

        return get

    @staticmethod
    def _shown(it: dict[str, Any], raw: Any) -> Any:
        """A toggle's bool, a choice's place among the options (-1: none of them), or a number."""
        if it["kind"] == "toggle":
            return bool(raw)
        if it["kind"] == "choice":
            return next((n for n, v in enumerate(it["_values"]) if v == raw or str(v) == str(raw)), -1)
        return raw if isinstance(raw, (int, float)) and math.isfinite(raw) else it["min"]

    # --- what the clients see ---

    def favorites(self) -> list[str]:
        keys: Any = FIRST_FAVORITES
        try:
            with open(self.favorites_path or "", encoding="utf-8") as fp:
                keys = json.load(fp)
        except (OSError, ValueError):
            pass
        known = {it["key"] for it in self.items}
        if not isinstance(keys, (list, tuple)):
            return []
        keys = dict.fromkeys(self._key(k) for k in keys if isinstance(k, str))  # they may be from before a rename
        return [k for k in keys if k in known][:MAX_FAVORITES]

    def menu(self) -> dict[str, Any]:
        with self.lock:
            self.load()
            return {"ver": self.ver, "items": [{k: v for k, v in it.items() if k[0] != "_"} for it in self.items],
                    "sections": self.sections}

    def values(self) -> dict[str, Any]:
        with self.lock:
            self.load()
            return self._values()

    def _values(self) -> dict[str, Any]:
        mode, get = self.mode(), self._getter()
        out: list[Any] = []
        locks: dict[str, list[int]] = {}  # what can be changed now but not while openpilot drives, by what it says then
        for n, it in enumerate(self.items):
            if any(self._refuses(r, mode, get) for r in it["_show"]):
                out.append(None)  # sunnylink hides it
            else:
                why = self._why(it, mode, get)
                out.append([self._shown(it, get(it["key"])), why])
                later = "" if why or mode == "on" else self._why(it, "on", get)
                if later:
                    locks.setdefault(later, []).append(n)
        return {"ver": self.ver, "mode": mode, "favorites": self.favorites(), "values": out, "locks": locks}

    def set(self, req: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        """Does one request whose PIN was right. 200 with the new values, or why not."""
        with self.lock:
            self.load()
            if "favorites" in req:
                keys = req["favorites"]
                known = {it["key"] for it in self.items}
                if not isinstance(keys, list) or len(keys) > MAX_FAVORITES or any(k not in known for k in map(str, keys)):
                    return 400, {"error": f"up to {MAX_FAVORITES} settings"}
                if not self.favorites_path:
                    return 500, {"error": "could not save favorites"}
                try:
                    with open(f"{self.favorites_path}.tmp", "w", encoding="utf-8") as fp:
                        json.dump(list(dict.fromkeys(map(str, keys))), fp)
                    os.replace(f"{self.favorites_path}.tmp", self.favorites_path)
                except OSError:
                    return 500, {"error": "could not save favorites"}
                return 200, self._values()
            if req.get("ver") != self.ver:
                return 409, {"error": "the menu has changed"}
            mode, get = self.mode(), self._getter()
            items = [it for it in self.items if it["key"] == req.get("key")]
            if not items:
                return 400, {"error": "no such setting"}
            why = "Not available now"
            for it in items:  # one key can be on two pages, with other limits
                if any(self._refuses(r, mode, get) for r in it["_show"]):
                    continue
                why = self._why(it, mode, get)
                if why:
                    continue
                raw = self._raw(it, req.get("value"))
                if raw is None:
                    why = "not a value for this setting"
                    continue
                try:
                    self.params.put(it["key"], raw)
                    if it.get("restarts") and mode != "park":
                        self.params.put("OnroadCycleRequested", True)  # as the comma's own settings screen does
                except Exception as exc:  # noqa: BLE001
                    return 500, {"error": f"could not save it ({type(exc).__name__})"}
                try:  # tells sunnylink's own page that something changed
                    self.params.put("ParamsVersion", int(self.params.get("ParamsVersion") or 0) + 1)
                except Exception:  # noqa: BLE001
                    pass
                self._caps_t = -1e9  # some settings change what the truck can do
                self.load()
                return 200, self._values()
            return 409, {"error": why}

    @staticmethod
    def _raw(it: dict[str, Any], value: Any) -> Any:
        """The value as the param stores it, or None if this setting cannot be that."""
        if it["kind"] == "toggle":
            return value if isinstance(value, bool) else None
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
            return None
        if it["kind"] == "choice":
            return it["_values"][value] if isinstance(value, int) and 0 <= value < len(it["_values"]) else None
        if not it["min"] <= value <= it["max"]:
            return None
        places = len(f"{it['step']:.6f}".rstrip("0").split(".")[1])
        near = round(it["min"] + round((value - it["min"]) / it["step"]) * it["step"], places)
        return near if abs(near - value) < 1e-3 else None


def read_mode(drive: Any, offroad_path: str = "/data/params/d/IsOffroad") -> str:
    """"park", "off" or "on" for SettingsStore. Whatever is not known counts as openpilot driving."""
    try:
        with open(offroad_path, "rb") as fp:
            if fp.read().strip() == b"1":
                return "park"
    except OSError:
        return "on"
    if drive is None or time.monotonic() - drive.engaged_t > ENGAGED_STALE_S:
        return "on"
    return "on" if drive.engaged else "off"


def make_handler(
    state_path: str,
    gate: ControlGate | None = None,
    drive: Drive | None = None,
    settings: SettingsStore | None = None,
):
    class Handler(http.server.BaseHTTPRequestHandler):
        server_version = "companion-srv"

        def _send(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self) -> None:  # noqa: N802
            path = self.path.partition("?")[0]
            if path == "/state":
                r = read_state(state_path, drive)
                r["control_ok"] = gate is not None and gate._pin() is not None
                self._send(200, json.dumps(r, separators=(",", ":")).encode("utf-8"), "application/json")
            elif path in ("/settings", "/settings/values") and settings is not None:
                try:
                    out = settings.menu() if path == "/settings" else settings.values()
                    self._answer(200, out)
                except Exception as exc:  # noqa: BLE001
                    self._answer(503, {"error": f"no settings menu ({type(exc).__name__})"})
            else:
                self._send(404, b'{"error":"not found"}', "application/json")

        def _answer(self, code: int, out: dict[str, Any]) -> None:
            self._send(code, json.dumps(out, separators=(",", ":")).encode("utf-8"), "application/json")

        def _set(self, body: bytes) -> tuple[int, dict[str, Any]]:
            with gate.lock:
                req, refusal = gate.authorize(body)
            if req is None:
                return refusal
            try:
                return settings.set(req)
            except Exception as exc:  # noqa: BLE001
                return 503, {"error": f"no settings menu ({type(exc).__name__})"}

        def _refuse(self) -> None:
            self._send(405, b'{"error":"read-only"}', "application/json")

        def do_POST(self) -> None:  # noqa: N802
            path = self.path.partition("?")[0]
            if gate is None or not (path == "/control" or (path == "/settings" and settings is not None)):
                self._refuse()
                return
            n = int(self.headers.get("Content-Length") or 0)
            if n <= 0 or n > MAX_BODY:
                self._send(413 if n > MAX_BODY else 400, b'{"error":"bad body size"}', "application/json")
                return
            peer = self.client_address[0] if self.client_address else "?"
            if path == "/settings":
                body = self.rfile.read(n)
                code, out = self._set(body)
                said = out.get("error", "ok")
                if code == 200 or code == 409:
                    req = json.loads(body)
                    said = f"{req.get('key', 'favorites')}={req.get('value', req.get('favorites'))} {said}"
                print(f"{time.strftime('%Y-%m-%d %H:%M:%S')} [companion-ctl] {peer} POST /settings -> {code} {said}", flush=True)
                self._answer(code, out)
                return
            code, out = gate.handle(self.rfile.read(n))
            print(
                f"{time.strftime('%Y-%m-%d %H:%M:%S')} [companion-ctl] {peer} POST /control -> {code} {out}",
                flush=True,
            )
            self._answer(code, out)

        do_PUT = do_DELETE = do_PATCH = _refuse  # noqa: N815

        def log_message(self, *_a: object) -> None:
            pass

    return Handler


class DualStackServer(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def server_bind(self) -> None:
        if self.address_family == socket.AF_INET6:
            self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 0)
        super().server_bind()


def make_server(bind: str, port: int, handler) -> http.server.ThreadingHTTPServer:
    cls = type("Srv", (DualStackServer,), {"address_family": socket.AF_INET6 if ":" in bind else socket.AF_INET})
    return cls((bind, port), handler)


def restart_when_built(every_s: float = 10.0) -> None:
    """After an update openpilot builds itself for a few minutes, and until then nothing of it can be imported. Wait for
    that and end: companion_autostart.sh starts this server again, now with everything."""
    test = "import sys; sys.path[:0] = ['/data/openpilot', '/data/openpilot/openpilot']; import cereal.messaging"
    while True:
        time.sleep(every_s)
        try:
            ok = subprocess.run([sys.executable, "-c", test], timeout=60, capture_output=True).returncode == 0
        except (OSError, subprocess.SubprocessError):
            ok = False
        if ok:
            print("[companion-srv] openpilot is ready now; starting again", flush=True)
            os._exit(0)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--state", default="/dev/shm/companion_state.json", help="what aicbm_link.py writes")
    p.add_argument("--bind", default="127.0.0.1", help="HTTP listen address (default: this comma only)")
    p.add_argument("--port", type=int, default=8099, help="HTTP port (default: 8099)")
    p.add_argument("--control", default="/dev/shm/companion_control.json", help="request file that aicbm_link.py reads")
    p.add_argument("--pin-file", default="/data/companion/control.pin", help="PIN file enabling POST /control")
    p.add_argument("--no-cereal", action="store_true", help="don't listen to openpilot (for host bench testing)")
    p.add_argument("--settings-menu", default=SETTINGS_MENU, help="sunnylink's settings menu (off if missing)")
    p.add_argument("--favorites", default="/data/companion/favorites.json", help="where the favorite settings are kept")
    a = p.parse_args()

    drive = None
    if not a.no_cereal:
        drive = Drive()
        if not drive.start():
            drive = None
            threading.Thread(target=restart_when_built, name="wait-for-openpilot", daemon=True).start()

    if drive is not None:
        drive.truck = TruckReader()
        drive.truck.start()
        drive.map = MapRunner(is_onroad)
        drive.map.start()

    settings = None
    if drive is not None:
        try:
            settings = SettingsStore(OpenpilotParams(), lambda: read_mode(drive), a.settings_menu, a.favorites)
            settings.menu()
        except Exception as exc:  # noqa: BLE001
            print(f"[companion-srv] settings unavailable ({type(exc).__name__}: {exc})", flush=True)
            settings = None

    gate = ControlGate(a.control, a.pin_file) if a.control and a.pin_file else None
    srv = make_server(a.bind, a.port, make_handler(a.state, gate=gate, drive=drive, settings=settings))
    mode = f"control via {a.control}" if gate else "read-only"
    print(
        f"[companion-srv] HTTP http://{a.bind}:{a.port}/ ({mode}) | "
        f"cereal={'off' if drive is None else 'on'} | "
        f"settings={'off' if settings is None else len(settings.items)}",
        flush=True,
    )
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        if drive is not None:
            drive.truck.stop()
            drive.map.stop()
            drive.stop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
