#!/usr/bin/env python3
"""The comma's end of the screen's Bluetooth link, next to BluePilot 8's own.

A Bluetooth LE channel (L2CAP, number 128) that carries JSON requests and answers. install.sh puts it in
/data/companion-bt as the service bp-companion-rfcomm; the name is from when it used RFCOMM. It needs no packages of its
own: only BluePilot's live feed, and the cryptography package BluePilot ships with.

The drive (speed, lanes, lead, limits, blind spots, steering...) comes from BluePilot's own reader, the one its phone
app uses. What BluePilot doesn't have comes from our server (server/companion_server.py, on 127.0.0.1:8099): A-ICBM, the
truck's gauges, the map and the settings. Without that server the screen still gets the drive.

The link is locked with the screen's BluePilot pairing (see Keys).
"""
from __future__ import annotations

import argparse
import ctypes
import hmac
import json
import math
import os
import shutil
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib
from typing import Any

BRIDGE_VERSION = "0.11.0"
MIN_PYTHON = (3, 8)
MS_TO_MPH = 2.2369362920544
DEFAULT_PSM = 0x0080  # Dynamic LE L2CAP CoC PSM (128), works on AGNOS ControllerMode=le
DEFAULT_UPSTREAM = "http://127.0.0.1:8099"
AF_BLUETOOTH = 31
BTPROTO_L2CAP = 0
BDADDR_LE_PUBLIC = 1
BDADDR_LE_RANDOM = 2
SOL_BLUETOOTH = 274
BT_SECURITY = 4
BT_SECURITY_LOW = 1
BT_SNDMTU = 12
BT_RCVMTU = 13
MAX_CHUNK = 224  # Fits inside 230-byte BLE L2CAP MPS (+2-byte SDU len = 226) with zero fragmentation


class Keys:
    """Who may talk to us: the screens (and phones) paired with BluePilot, and nobody else.

    BluePilot keeps a secret per paired device that only root can read. As the service starts, root makes another key from
    each (--write-keys) for this link alone, so this program never holds the pairing itself. A link starts with a hello,
    a random number each way; from there on everything is AES-256-GCM with keys for that one connection.

    Screens from before this don't say hello. They are let in until one that does has been here (the file "locked").
    """

    PURPOSE = b"bluepilot-companion-screen link v1"

    def __init__(self, path: str) -> None:
        self.path = path
        self.lock_path = os.path.join(os.path.dirname(path), "locked")
        self.started = time.monotonic()

    @classmethod
    def write(cls, path: str) -> int:
        """As root. BluePilot's own code finds and reads the pairings."""
        sys.path[:0] = [p for p in ("/data/openpilot/openpilot", "/data/openpilot") if os.path.isdir(p)]
        from bluepilot.system.bluetooth import bond  # type: ignore[import-not-found]
        made = [{"id": b.id, "file": str(bond._files(b.id)[0]), "key": hmac.digest(b.secret, cls.PURPOSE, "sha256").hex()}
                for b in bond.phones()]
        new, folder = path + ".new", os.stat(os.path.dirname(path))
        if os.path.lexists(new):
            os.unlink(new)
        with os.fdopen(os.open(new, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as fp:
            json.dump({"folder": str(bond.BOND_FILE.parent), "keys": made}, fp)
            os.fchown(fp.fileno(), folder.st_uid, folder.st_gid)
        os.replace(new, path)
        return len(made)

    def read(self) -> list[bytes]:
        """One per device that is still paired: BluePilot removes the file of one it forgets."""
        try:
            with open(self.path, encoding="utf-8") as fp:
                return [bytes.fromhex(k["key"]) for k in json.load(fp)["keys"] if os.path.exists(k["file"])]
        except (OSError, ValueError, KeyError, TypeError):
            return []

    def locked(self) -> bool:
        return os.path.exists(self.lock_path)

    def lock(self) -> None:
        if not self.locked():
            with open(self.lock_path, "w", encoding="utf-8"):
                pass
            print("[bp-bt] locked: from now on only paired screens", flush=True)

    def stranger(self) -> None:
        """Perhaps it was paired after we started: then start again, and root looks again. Only when there really is a new
        pairing (their names anyone may list), or whoever is near could keep us starting over."""
        try:
            with open(self.path, encoding="utf-8") as fp:
                last = json.load(fp)
            there = {n for n in os.listdir(last["folder"]) if n.startswith("bond") and n.endswith(".json")}
            new = there - {os.path.basename(k["file"]) for k in last["keys"]}
        except (OSError, ValueError, KeyError, TypeError):
            return
        if new and time.monotonic() - self.started > 20 and os.environ.get("INVOCATION_ID"):  # only under systemd
            print("[bp-bt] BluePilot has a new pairing: starting again to read it", flush=True)
            os._exit(0)


class Seal:
    """One connection's encryption, once both sides have said hello."""

    def __init__(self, keys: list[bytes], theirs: bytes, ours: bytes) -> None:
        self.tries, self.hello = keys, theirs + ours
        self.incoming: Any = None
        self.outgoing: Any = None
        self.got = self.sent = 0

    @staticmethod
    def _gcm(key: bytes, way: bytes, hello: bytes) -> Any:
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        return AESGCM(hmac.digest(key, way + b"\0" + hello, "sha256"))

    def open(self, data: bytes) -> bytes | None:
        number = self.got.to_bytes(12, "big")
        for key in [None] if self.incoming else self.tries:
            box = self.incoming or self._gcm(key, b"to comma", self.hello)
            try:
                plain = box.decrypt(number, data, None)
            except Exception:  # InvalidTag, or too short to be one
                continue
            if self.incoming is None:
                self.incoming, self.outgoing = box, self._gcm(key, b"to screen", self.hello)
            self.got += 1
            return plain
        return None

    def close(self, plain: bytes) -> bytes:
        self.sent += 1
        return self.outgoing.encrypt((self.sent - 1).to_bytes(12, "big"), plain, None)


class UpstreamHttp:
    """Forwards RPC calls to an existing local companion_server.py (if running)."""

    def __init__(self, base_url: str) -> None:
        self.base = base_url.rstrip("/")
        self._down_until = 0.0

    def available(self) -> bool:
        return bool(self.base) and time.monotonic() >= self._down_until

    def call(self, op: str, body: dict[str, Any] | None) -> tuple[int, Any] | None:
        if not self.available():
            return None
        routes = {
            "state": ("GET", "/state"),
            "state_own": ("GET", "/state?own=1"),  # without what BluePilot's feed has; an older server sends it all
            "settings": ("GET", "/settings"),
            "settings_values": ("GET", "/settings/values"),
            "control": ("POST", "/control"),
            "set_settings": ("POST", "/settings"),
        }
        route = routes.get(op)
        if route is None:
            return 404, {"error": "unknown op"}
        method, path = route
        data = json.dumps(body, separators=(",", ":")).encode("utf-8") if method == "POST" else None
        headers = {"Content-Type": "application/json"} if data is not None else {}
        req = urllib.request.Request(self.base + path, data=data, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=1.5) as resp:
                raw = resp.read().decode("utf-8", "replace")
                try:
                    return resp.status, json.loads(raw)
                except ValueError:
                    return resp.status, {"raw": raw}
        except urllib.error.HTTPError as err:
            raw = err.read().decode("utf-8", "replace")
            try:
                return err.code, json.loads(raw)
            except ValueError:
                return err.code, {"error": raw or str(err)}
        except OSError:
            self._down_until = time.monotonic() + 5.0
            return None


class BluePilotFeed:
    """The drive as BluePilot itself reads it for its phone app, in the words the screen knows.

    bluepilot/system/bluetooth/onroad_frame.py does the reading (never creating a queue), so what the screen shows is
    what the app and the comma show. Only what that frame leaves out is taken from the same messages here.
    """

    SERVICES = ("modelV2", "carState", "selfdriveState", "radarState", "longitudinalPlan", "longitudinalPlanSP",
                "liveMapDataSP", "carStateBP", "gpsLocationExternal")
    FRESH_S = 2.5
    START_OVER_S = 15.0  # nothing heard for so long: the drive is over, and the next one may have new queues

    def __init__(self) -> None:
        self._make: Any = None
        self._failed = False
        self._source: Any = None
        self._was: dict[str, Any] = {}
        self._seen: dict[str, float] = {}
        self._made = 0.0
        self._told = ""
        self._lock = threading.Lock()
        self.comma: Any = None  # a CommaItself

    def _ready(self) -> bool:
        if self._make is None and not self._failed:
            for path in ("/data/openpilot/openpilot", "/data/openpilot"):
                if os.path.isdir(path) and path not in sys.path:
                    sys.path.insert(0, path)
            try:
                from bluepilot.system.bluetooth.onroad_frame import OnroadSource  # type: ignore[import-not-found]
                self._make = OnroadSource
            except Exception as exc:
                self._failed = True
                print(f"[bp-bt] no live feed from this BluePilot ({type(exc).__name__}: {exc})", flush=True)
        return self._make is not None

    def ready(self) -> bool:
        with self._lock:
            return self._ready()

    def source(self, services: tuple[str, ...]) -> Any:
        return self._make(services)

    def _heard(self, name: str, now: float, within: float = FRESH_S) -> Any:
        return self._was.get(name) if now - self._seen.get(name, -1e9) < within else None

    def state(self) -> dict[str, Any] | None:
        """The drive right now, or None: parked, or a BluePilot that reads it some other way."""
        with self._lock:
            try:
                return self._state()
            except Exception as exc:  # BluePilot changed: the screen does without, and the log says why, once
                if self._told != str(exc):
                    self._told = str(exc)
                    print(f"[bp-bt] live feed: {type(exc).__name__}: {exc}", flush=True)
                return None

    def _state(self) -> dict[str, Any] | None:
        if not self._ready():
            return None
        now = time.monotonic()
        if self._source is None or now - max([self._made, *self._seen.values()]) > self.START_OVER_S:
            self._source, self._made, self._was, self._seen = self._make(self.SERVICES), now, {}, {}
        self._source.poll()
        for name, message in self._source.latest.items():
            if message is not self._was.get(name):
                self._was[name], self._seen[name] = message, now
        car, model = self._heard("carState", now), self._heard("modelV2", now)
        if car is None or model is None or self._heard("selfdriveState", now) is None:
            return None
        for name in [n for n in self._was if self._heard(n, now) is None]:
            self._source.latest.pop(name, None)  # it would go on showing the last one
            del self._was[name]
        told = self._source.message()
        return self._words(told["frame"], car, model, now) if told else None

    def _words(self, frame: dict[str, Any], car: Any, model: Any, now: float) -> dict[str, Any]:
        its, mph = frame["car"], MS_TO_MPH
        cruise = round((frame["assist"]["setSpeedKph"] or 0) / 1.609344, 1)
        engaged = frame["assist"]["status"] != "disengaged"
        out: dict[str, Any] = {
            "v_mph": round(abs(its["speedMps"]) * mph, 2),
            "a_ego": its["accelMps2"],
            "engaged": engaged,
            "cluster_mph": cruise,
            "saved_mph": cruise,
            "target_mph": cruise if engaged else 0.0,
            "steer_deg": round(its["steeringDeg"], 1),
            "brake": its["brakeLights"],
            "gear": "reverse" if frame["reverse"] else str(car.gearShifter).lower(),
            "blind_spot": "L" * its["leftBlindspot"] + "R" * its["rightBlindspot"],
            "model": {
                "path": self._pts(frame["path"], 3),
                "lanes": [{"p": round(lane["prob"], 2), "pts": self._pts(lane["line"], 2)} for lane in frame["lanes"]],
                "edges": [self._pts(edge["line"], 2) for edge in frame["edges"]],
                "edge_std": [round(edge["std"], 1) for edge in frame["edges"]],
                "desired_accel": self._num(model.action.desiredAcceleration, 2),
            },
        }
        if self._heard("radarState", now) is not None and frame["leads"]:
            lead = frame["leads"][0]
            out["lead"] = {"d_m": round(lead["distanceM"], 1),
                           "v_mph": round(max(0.0, its["speedMps"] + lead["relSpeedMps"]) * mph, 1)}
        plan = self._heard("longitudinalPlan", now)
        if plan is not None:
            in_2_s = next((v for t, v in zip(model.velocity.t, model.velocity.x) if t >= 2.0), None)
            out["plan"] = {"a_target": self._num(plan.aTarget, 2),
                           "model_v_mph": None if in_2_s is None else self._num(in_2_s * mph, 1)}
        limit, road = frame["speedLimit"], self._heard("liveMapDataSP", now, 5.0)
        if limit is not None or road is not None:
            valid = limit is not None and limit["valid"] and (limit["valueMps"] or 0) > 0.5
            out["speed_limit"] = {"valid": valid, "mph": round(limit["valueMps"] * mph) if valid else None,
                                  "ahead_mph": None, "ahead_m": None}
            if road is not None and road.speedLimitAheadValid and road.speedLimitAhead > 0.5:
                out["speed_limit"].update(ahead_mph=round(road.speedLimitAhead * mph),
                                          ahead_m=self._num(road.speedLimitAheadDistance, 0))
        bp = self._heard("carStateBP", now)
        if bp is not None and bp.hybridBattery.dataAvailable:
            out["truck"] = {"hv_soc_pct": round(frame["hybrid"]["socPct"], 1)}
        aid = frame.get("parkAid")
        if aid and aid["rearOn"]:
            out["behind"] = {"near": [zone or 15 for zone in aid["rear"]], "cross": ""}  # 0 is a sensor that is off
        said = frame.get("alert")
        if said:  # what the comma itself shows, in its own words
            out["alert"] = {"title": self._line(said.get("title")), "detail": self._line(said.get("detail")), "status": said.get("status"),
                            "size": said.get("size"), "event": said.get("event")}
        if frame.get("laneChange"):
            out["lane_change"] = {"to": frame["laneChange"], "state": frame.get("laneChangeState")}
        if frame.get("e2eAlert"):
            out["notice"] = frame["e2eAlert"]
        place: dict[str, Any] = {}
        gps = self._heard("gpsLocationExternal", now, 5.0)
        if gps is not None and gps.hasFix and (gps.latitude or gps.longitude):
            place = {"here": {"lat": round(gps.latitude, 6), "lon": round(gps.longitude, 6), "head": round(gps.bearingDeg, 1)},
                     "age_s": round(now - self._seen["gpsLocationExternal"], 2)}
        if road is not None and frame["roadName"]:
            place["road"] = frame["roadName"][:40]
        if place:
            out["map"] = place
        return out

    @staticmethod
    def _line(words: Any) -> str:
        return " ".join(str(words or "").split())[:80]

    @staticmethod
    def _num(value: float, places: int) -> float | None:
        return round(float(value), places) if math.isfinite(value) else None

    @staticmethod
    def _pts(line: dict[str, list[float]], step: int) -> list[list[float]]:
        return [[round(x, 1), round(y, 2)] for x, y in zip(line["x"][::step], line["y"][::step]) if x <= 100.0]


FROM_BLUEPILOT = ("model", "plan", "speed_limit", "gear", "steer_deg", "blind_spot", "alert", "lane_change", "notice")


class CommaItself:
    """How the comma is doing, for the screen's Details page, and its bookmark: both the way BluePilot does them itself."""

    STOPS_AT = {"mici": 100}  # Celsius, in BluePilot's hardwared.py; the others 96

    def __init__(self, feed: BluePilotFeed) -> None:
        self._feed = feed
        self._source: Any = None
        self._was: Any = None
        self._heard = -1e9
        self._marked = -1e9
        self._told = ""
        self._lock = threading.Lock()

    def _but(self, exc: Exception) -> None:
        if self._told != str(exc):
            self._told = str(exc)
            print(f"[bp-bt] the comma itself: {type(exc).__name__}: {exc}", flush=True)

    def read(self) -> tuple[int, dict[str, Any]]:
        with self._lock:
            try:
                return self._read()
            except Exception as exc:
                self._but(exc)
                return 501, {"error": "this BluePilot doesn't say"}

    def _read(self) -> tuple[int, dict[str, Any]]:
        if not self._feed.ready():
            return 501, {"error": "this BluePilot doesn't say"}
        if self._source is None:
            self._source = self._feed.source(("deviceState",))
        self._source.poll()
        now, device = time.monotonic(), self._source.latest.get("deviceState")
        if device is not None and device is not self._was:
            self._was, self._heard = device, now
        if now - self._heard > 3.0:  # the first time, or it has stopped
            return 503, {"error": "nothing yet"}
        heat = {"ok": 0, "overheated": 1, "critical": 2}.get(str(device.thermalStatus))
        out: dict[str, Any] = {
            "cores": [int(v) for v in device.cpuUsagePercent], "gpu": int(device.gpuUsagePercent), "memory": int(device.memoryUsagePercent),
            "cpu_c": _warmest(device.cpuTempC), "gpu_c": _warmest(device.gpuTempC), "memory_c": _warmest([device.memoryTempC]),
            "hottest_c": _warmest([device.maxTempC]), "stops_c": self.STOPS_AT.get(str(device.deviceType), 96),
            "fan": int(device.fanSpeedPercentDesired), "heat": heat,
        }
        try:
            disk = shutil.disk_usage("/data")
            out["disk_gb"], out["free_gb"] = round(disk.total / 1e9, 1), round(disk.free / 1e9, 1)
            with open("/proc/meminfo", encoding="ascii") as f:
                out["memory_mb"] = int(f.readline().split()[1]) // 1024
            with open("/proc/uptime", encoding="ascii") as f:
                out["up_s"] = int(float(f.read().split()[0]))
            with open("/data/openpilot/BPVERSION", encoding="utf-8") as f:
                out["bluepilot"] = f.read(24).strip()
        except (OSError, ValueError, IndexError):
            pass  # a dash on the screen
        return 200, {k: v for k, v in out.items() if v is not None}

    def bookmark(self) -> tuple[int, dict[str, Any]]:
        """Asks the comma's own screen to press its bookmark button, as BluePilot does for its phone app."""
        with self._lock:
            try:
                if not self._feed.ready():
                    return 404, {"error": "no bookmarks in this BluePilot"}
                from bluepilot.system.bluetooth import phone_bookmark  # type: ignore[import-not-found]
            except ImportError:
                return 404, {"error": "no bookmarks in this BluePilot"}
            now = time.monotonic()
            if now - self._marked < 2.0:
                return 200, {"ok": True}  # the same moment
            try:
                if phone_bookmark.request():
                    self._marked = now
                    return 200, {"ok": True}
            except Exception as exc:
                self._but(exc)
            return 500, {"error": "the comma could not bookmark"}


def _warmest(temps: Any) -> float | None:
    known = [float(t) for t in temps if math.isfinite(t) and 0 < t < 150]  # a sensor that isn't there says 0 or -40
    return round(max(known), 1) if known else None


def whole_state(upstream: UpstreamHttp, feed: BluePilotFeed) -> tuple[int, Any]:
    """The drive from BluePilot, and on top what only our own server knows: A-ICBM, the truck's gauges, the map."""
    drive = feed.state()
    told = upstream.call("state" if drive is None else "state_own", None)
    own = told[1] if told is not None and told[0] == 200 and isinstance(told[1], dict) else None
    if own is None:
        if drive is not None:
            drive["control"] = {"paused": False, "aicbm_enabled": True, "dashcam": False, "features": {"autospeed": {"on": False}}}
        return 200, {"state": drive, "age_s": 0.0 if drive else 999.0, "stale_s": 2.0, "control_ok": False}
    if drive is None:
        return 200, own
    state = own.get("state")
    if not isinstance(state, dict) or own.get("age_s", 1e9) > max(2.0, own.get("stale_s", 2.0)):
        # A-ICBM has stopped. The drive goes on, without anything it said.
        state, own = {"control": {"aicbm_enabled": False}}, {**own, "age_s": 0.0, "control_ok": False}
    both = {**drive, **{k: v for k, v in state.items() if v is not None}}
    both.update({k: drive[k] for k in FROM_BLUEPILOT if k in drive})
    if isinstance(drive.get("truck"), dict) and isinstance(state.get("truck"), dict):
        both["truck"] = {**drive["truck"], **{k: v for k, v in state["truck"].items() if v is not None}}
    return 200, {**own, "state": both}


def handle_client(conn: socket.socket, peer: Any, upstream: UpstreamHttp, feed: BluePilotFeed, keys: Keys) -> None:
    snd_mtu = MAX_CHUNK
    try:
        raw_mtu = conn.getsockopt(SOL_BLUETOOTH, BT_SNDMTU, 2)
        mtu = struct.unpack("<H", raw_mtu)[0]
        if mtu > 0:
            snd_mtu = min(MAX_CHUNK, mtu)
    except OSError:
        pass
    print(f"[bp-bt] client connected: {peer} chunk={snd_mtu}", flush=True)
    conn.settimeout(10.0)
    buf = b""
    packer = zlib.compressobj(6)  # one for the whole connection: most of an answer was in the one before
    handled = 0
    seal: Seal | None = None
    reason = "eof"
    try:
        while True:
            while (len(buf) < 5 or len(buf) < 5 + struct.unpack("<I", buf[1:5])[0]) if seal else b"\n" not in buf:
                chunk = conn.recv(8192)
                if not chunk:
                    return
                buf += chunk
                if len(buf) > 65536:
                    reason = "rx_overflow"
                    return
            if seal:
                size = struct.unpack("<I", buf[1:5])[0]
                plain = seal.open(buf[5:5 + size]) if buf[:1] == b"S" else None
                buf = buf[5 + size:]
                if plain is None:
                    reason = "not one of ours"
                    if seal.incoming is None:
                        keys.stranger()
                    return
                line = plain
                if seal.got == 1:
                    keys.lock()
            else:
                line, buf = buf.split(b"\n", 1)
            if not line.strip():
                continue
            try:
                req = json.loads(line.decode("utf-8"))
                req_id = int(req.get("id", 0))
                op = str(req.get("op", ""))
                body = req.get("body") if isinstance(req.get("body"), dict) else None
            except Exception as exc:
                print(f"[bp-bt] bad json from {peer}: {exc}", flush=True)
                continue

            hello = None
            if op == "hello" and seal is None:
                known = keys.read()
                try:
                    theirs = bytes.fromhex(str(req.get("nonce", "")))
                except ValueError:
                    theirs = b""
                if len(theirs) != 16:
                    code, out = 400, {"error": "bad hello"}
                elif not known:
                    keys.stranger()
                    code, out = 503, {"error": "no screen is paired with BluePilot"}
                else:
                    ours = os.urandom(16)
                    hello = Seal(known, theirs, ours)
                    code, out = 200, {"nonce": ours.hex()}
            elif seal is None and op != "version" and keys.locked():
                reason = "not locked with its pairing"
                return
            elif op == "version":
                code, out = 200, {
                    "version": BRIDGE_VERSION,
                    "upstream": upstream.base,
                    "upstream_reachable": upstream.available(),
                }
            elif op == "state":
                code, out = whole_state(upstream, feed)
            elif op == "device":
                code, out = feed.comma.read()
            elif op == "bookmark":
                code, out = feed.comma.bookmark()
            else:
                code, out = upstream.call(op, body) or (404, {"error": "upstream companion_server not running"})

            reply = json.dumps({"id": req_id, "code": code, "body": out}, separators=(",", ":")).encode("utf-8")
            if seal:
                reply = seal.close(packer.compress(reply) + packer.flush(zlib.Z_SYNC_FLUSH))
                reply = b"S" + struct.pack("<I", len(reply)) + reply
            elif req.get("z") == 1:  # asked for by screens that can read it
                packed = packer.compress(reply) + packer.flush(zlib.Z_SYNC_FLUSH)
                reply = b"Z" + struct.pack("<I", len(packed)) + packed
            else:
                reply += b"\n"
            for off in range(0, len(reply), snd_mtu):
                part = reply[off:off + snd_mtu]
                sent = 0
                while sent < len(part):
                    n = conn.send(part[sent:])
                    if n <= 0:
                        reason = "tx_zero"
                        return
                    sent += n
            seal = seal or hello
            handled += 1
            if handled == 1:
                print(f"[bp-bt] first rpc ok: op={op} code={code} bytes={len(reply)}", flush=True)
    except OSError as exc:
        reason = f"oserror:{exc}"
    finally:
        conn.close()
        print(f"[bp-bt] client disconnected: {peer} handled={handled} reason={reason}", flush=True)


def bind_le_l2cap(psm: int) -> socket.socket:
    """Create and bind an LE L2CAP CoC (SOCK_SEQPACKET) listening socket (works on ControllerMode=le)."""
    libc = ctypes.CDLL("libc.so.6", use_errno=True)
    srv = socket.socket(AF_BLUETOOTH, socket.SOCK_SEQPACKET, BTPROTO_L2CAP)
    try:
        try:
            srv.setsockopt(SOL_BLUETOOTH, BT_SECURITY, struct.pack("BB", BT_SECURITY_LOW, 0))
        except OSError:
            pass
        # struct sockaddr_l2 { uint16 family, uint16 psm, uint8 bdaddr[6], uint16 cid, uint8 bdaddr_type, uint8 pad }
        addr = struct.pack("<HH6sHBB", AF_BLUETOOTH, psm, b"\x00" * 6, 0, BDADDR_LE_RANDOM, 0)
        if libc.bind(srv.fileno(), addr, len(addr)) != 0:
            err = ctypes.get_errno()
            raise OSError(err, os.strerror(err))
        srv.listen(2)
        return srv
    except Exception:
        srv.close()
        raise


def serve_l2cap(psm: int, upstream: UpstreamHttp, feed: BluePilotFeed, keys: Keys) -> None:
    while True:
        srv = None
        try:
            srv = bind_le_l2cap(psm)
            print(f"[bp-bt] listening on BLE L2CAP CoC PSM 0x{psm:04x} ({psm}) (upstream={upstream.base})", flush=True)
            while True:
                conn, peer = srv.accept()
                threading.Thread(target=handle_client, args=(conn, peer, upstream, feed, keys), daemon=True).start()
        except OSError as exc:
            print(f"[bp-bt] waiting for BLE adapter ({exc})", flush=True)
            time.sleep(3.0)
        finally:
            if srv is not None:
                srv.close()


def serve_tcp(port: int, upstream: UpstreamHttp, feed: BluePilotFeed, keys: Keys) -> None:
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(2)
    print(f"[bp-bt] TCP bench mode on 127.0.0.1:{port} (upstream={upstream.base})", flush=True)
    try:
        while True:
            conn, peer = srv.accept()
            threading.Thread(target=handle_client, args=(conn, peer, upstream, feed, keys), daemon=True).start()
    finally:
        srv.close()


def self_check(upstream_url: str) -> tuple[bool, dict[str, Any]]:
    py_ok = sys.version_info >= MIN_PYTHON
    bt_api = hasattr(socket, "AF_BLUETOOTH") and hasattr(socket, "BTPROTO_L2CAP")
    l2cap_sock = False
    l2cap_err = ""
    if bt_api:
        try:
            s = socket.socket(AF_BLUETOOTH, socket.SOCK_SEQPACKET, BTPROTO_L2CAP)
            s.close()
            l2cap_sock = True
        except OSError as exc:
            l2cap_err = str(exc)
    cereal_ok = False
    try:
        import importlib.util
        cereal_ok = importlib.util.find_spec("cereal") is not None
    except Exception:
        cereal_ok = False
    upstream_ok = False
    if upstream_url:
        try:
            req = urllib.request.Request(upstream_url.rstrip("/") + "/state", method="GET")
            with urllib.request.urlopen(req, timeout=0.6) as resp:
                upstream_ok = resp.status == 200
        except Exception:
            upstream_ok = False
    ok = py_ok and bt_api and (l2cap_sock or os.environ.get("BP_ALLOW_NO_BT_SOCKET") == "1")
    try:
        import cryptography.hazmat.primitives.ciphers.aead  # noqa: F401
        can_lock = True
    except Exception:
        can_lock = False
    return ok, {
        "bridge_version": BRIDGE_VERSION,
        "python_version": f"{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}",
        "python_ok": py_ok,
        "af_bluetooth": bt_api,
        "l2cap_socket_ok": l2cap_sock,
        "l2cap_error": l2cap_err,
        "cereal_available": cereal_ok,
        "can_lock": can_lock,
        "upstream_reachable": upstream_ok,
        "compatible": ok,
    }


def main() -> int:
    p = argparse.ArgumentParser(description="BluePilot Companion BLE L2CAP CoC bridge")
    p.add_argument("--psm", type=int, default=DEFAULT_PSM, help="LE L2CAP CoC PSM (default: 128 / 0x0080)")
    p.add_argument("--channel", type=int, default=0, help="Deprecated alias for --psm")
    p.add_argument("--upstream", default=DEFAULT_UPSTREAM, help="Local companion HTTP URL (default: http://127.0.0.1:8099)")
    p.add_argument("--tcp", type=int, default=0, help="Bench-test over localhost TCP instead of BLE L2CAP")
    p.add_argument("--version", action="store_true", help="Print bridge version and exit")
    p.add_argument("--self-check", action="store_true", help="Run JSON compatibility self-check and exit")
    p.add_argument("--keys", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "keys.json"), help="Where the link's keys are kept")
    p.add_argument("--write-keys", action="store_true", help="As root: make them from BluePilot's pairings, and exit")
    args = p.parse_args()

    if args.version:
        print(BRIDGE_VERSION)
        return 0
    if args.self_check:
        ok, info = self_check(args.upstream)
        print(json.dumps(info, separators=(",", ":")))
        return 0 if ok else 3

    if args.write_keys:
        print(f"[bp-bt] paired with BluePilot: {Keys.write(args.keys)}")
        return 0

    psm = args.psm if args.psm >= 0x80 else DEFAULT_PSM
    upstream = UpstreamHttp(args.upstream)
    feed, keys = BluePilotFeed(), Keys(args.keys)
    feed.comma = CommaItself(feed)
    if args.tcp:
        serve_tcp(args.tcp, upstream, feed, keys)
    else:
        serve_l2cap(psm, upstream, feed, keys)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
