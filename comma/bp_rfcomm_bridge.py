#!/usr/bin/env python3
"""Optional Tier 2 Bluetooth RFCOMM companion bridge for BluePilot 8 (channel 22).

Runs completely outside /data/openpilot (e.g. /data/companion-bt/bp_rfcomm_bridge.py) with
zero external dependencies (Python 3 stdlib only).

Modes:
  1. Bridge mode (automatic when a local companion HTTP server is listening on 127.0.0.1:8099):
     Forwards newline-delimited JSON RPCs over Bluetooth RFCOMM channel 22 straight to
     http://127.0.0.1:8099 (/state, /settings, /settings/values, /control) — unlocking full
     A-ICBM controls, Ford/vehicle CAN gauges, reverse sensors, and offline map over Bluetooth.
  2. Standalone BluePilot mode (when no local HTTP server is running):
     Reads openpilot cereal messages read-only (never creating queues) and streams rich
     driving telemetry + GPS/map position (unlocking the Pi's offline map, blind-spot cues,
     steering angle, reverse gear, speed limits, model lanes/edges, and hybrid SOC).
"""
from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib
from typing import Any

BRIDGE_VERSION = "0.5.0"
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


class CerealFallback:
    """Read-only cereal reader used when no local companion HTTP server is running."""

    SERVICES = (
        "carState",
        "selfdriveState",
        "modelV2",
        "radarState",
        "liveMapDataSP",
        "gpsLocationExternal",
        "liveLocationKalman",
        "carStateBP",
    )

    def __init__(self) -> None:
        self._ready = False
        self._failed = False
        self._messaging = None
        self._socks: dict[str, Any] = {}
        self._latest: dict[str, Any] = {}
        self._seen_at: dict[str, float] = {}
        self._lock = threading.Lock()

    def _init(self) -> bool:
        if self._ready:
            return True
        if self._failed:
            return False
        for p in ("/data/openpilot", "/data/openpilot/openpilot"):
            if os.path.isdir(p) and p not in sys.path:
                sys.path.insert(0, p)
        try:
            from cereal import messaging  # type: ignore[import-not-found]
            self._messaging = messaging
            self._ready = True
            return True
        except Exception:
            self._failed = True
            return False

    def _poll(self) -> None:
        if not self._init() or self._messaging is None:
            return
        now = time.monotonic()
        for svc in self.SERVICES:
            sock = self._socks.get(svc)
            if sock is None:
                # Never create a msgq file as another user; subscribe only once publisher created it.
                if not os.path.exists(f"/dev/shm/msgq_{svc}"):
                    continue
                try:
                    sock = self._socks[svc] = self._messaging.sub_sock(svc, conflate=True)
                except Exception:
                    continue
            try:
                msg = self._messaging.recv_one_or_none(sock)
            except Exception:
                continue
            if msg is not None:
                self._latest[svc] = msg
                self._seen_at[svc] = now

    @staticmethod
    def _pts(line: Any) -> list[list[float]]:
        out = []
        for x, y in zip(line.x, line.y):
            fx, fy = float(x), float(y)
            if math.isfinite(fx) and math.isfinite(fy) and 0 <= fx < 200 and abs(fy) < 100:
                out.append([round(fx, 2), round(fy, 2)])
        return out

    def build_state(self) -> dict[str, Any]:
        with self._lock:
            self._poll()
            now = time.monotonic()
            car_msg = self._latest.get("carState")
            if car_msg is None or now - self._seen_at.get("carState", 0.0) > 2.5:
                return {"state": None, "age_s": 999.0, "stale_s": 2.0, "control_ok": False}

            car = car_msg.carState
            sd_msg = self._latest.get("selfdriveState")
            sd = sd_msg.selfdriveState if sd_msg is not None and now - self._seen_at.get("selfdriveState", 0.0) < 2.5 else None
            engaged = bool(sd.enabled) if sd is not None else False
            cruise_mph = float(car.cruiseState.speed) * MS_TO_MPH if car.cruiseState.available else 0.0

            bsm = ""
            if getattr(car, "leftBlindspot", False):
                bsm += "L"
            if getattr(car, "rightBlindspot", False):
                bsm += "R"

            state: dict[str, Any] = {
                "v_mph": round(abs(float(car.vEgo)) * MS_TO_MPH, 2),
                "a_ego": round(float(car.aEgo), 3),
                "engaged": engaged,
                "cluster_mph": round(cruise_mph, 1),
                "saved_mph": round(cruise_mph, 1),
                "target_mph": round(cruise_mph, 1) if engaged else 0.0,
                "steer_deg": round(float(car.steeringAngleDeg), 1),
                "brake": bool(car.brakePressed),
                "gear": str(car.gearShifter),
                "blind_spot": bsm,
                "control": {
                    "paused": False,
                    "aicbm_enabled": True,
                    "dashcam": False,
                    "features": {"autospeed": {"on": False}},
                },
            }

            rad_msg = self._latest.get("radarState")
            if rad_msg is not None and now - self._seen_at.get("radarState", 0.0) < 2.5:
                lead = rad_msg.radarState.leadOne
                if lead.status:
                    state["lead"] = {
                        "d_m": round(float(lead.dRel), 1),
                        "v_mph": round(float(lead.vLead) * MS_TO_MPH, 1),
                    }

            mod_msg = self._latest.get("modelV2")
            if mod_msg is not None and now - self._seen_at.get("modelV2", 0.0) < 2.5:
                m = mod_msg.modelV2
                lanes = []
                for idx in range(min(len(m.laneLines), len(m.laneLineProbs))):
                    lanes.append({"pts": self._pts(m.laneLines[idx]), "p": round(float(m.laneLineProbs[idx]), 2)})
                edges = [self._pts(e) for e in m.roadEdges]
                state["model"] = {"path": self._pts(m.position), "lanes": lanes, "edges": edges}

            # GPS & Map data (unlocks the Pi's offline OpenStreetMap view!)
            map_block: dict[str, Any] = {}
            gps_msg = self._latest.get("gpsLocationExternal")
            if gps_msg is not None and now - self._seen_at.get("gpsLocationExternal", 0.0) < 5.0:
                g = gps_msg.gpsLocationExternal
                if math.isfinite(g.latitude) and math.isfinite(g.longitude) and (g.latitude != 0 or g.longitude != 0):
                    map_block["here"] = {
                        "lat": round(float(g.latitude), 6),
                        "lon": round(float(g.longitude), 6),
                        "head": round(float(g.bearingDeg), 1),
                    }
                    map_block["age_s"] = round(now - self._seen_at["gpsLocationExternal"], 2)

            lmd_msg = self._latest.get("liveMapDataSP")
            if lmd_msg is not None and now - self._seen_at.get("liveMapDataSP", 0.0) < 5.0:
                lmd = lmd_msg.liveMapDataSP
                if getattr(lmd, "currentRoadName", ""):
                    map_block["road"] = str(lmd.currentRoadName)[:40]
                if getattr(lmd, "speedLimitValid", False) and float(lmd.speedLimit) > 0:
                    sl = {"valid": True, "mph": round(float(lmd.speedLimit) * MS_TO_MPH, 1)}
                    if getattr(lmd, "speedLimitAheadValid", False) and float(lmd.speedLimitAhead) > 0:
                        sl["ahead_mph"] = round(float(lmd.speedLimitAhead) * MS_TO_MPH, 1)
                        sl["ahead_m"] = round(float(lmd.speedLimitAheadDistance), 1)
                    state["speed_limit"] = sl
            if map_block:
                state["map"] = map_block

            bp_msg = self._latest.get("carStateBP")
            if bp_msg is not None and now - self._seen_at.get("carStateBP", 0.0) < 2.5:
                hb = bp_msg.carStateBP.hybridBattery
                if hb.dataAvailable:
                    state["truck"] = {"hv_soc_pct": round(float(hb.socActual), 1)}

            return {
                "state": state,
                "age_s": round(now - self._seen_at["carState"], 2),
                "stale_s": 2.0,
                "control_ok": False,
            }


def handle_client(conn: socket.socket, peer: Any, upstream: UpstreamHttp, cereal: CerealFallback) -> None:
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
    reason = "eof"
    try:
        while True:
            while b"\n" not in buf:
                chunk = conn.recv(8192)
                if not chunk:
                    return
                buf += chunk
                if len(buf) > 65536:
                    reason = "rx_overflow"
                    return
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

            if op == "version":
                code, out = 200, {
                    "version": BRIDGE_VERSION,
                    "upstream": upstream.base,
                    "upstream_reachable": upstream.available(),
                }
            else:
                res = upstream.call(op, body)
                if res is not None:
                    code, out = res
                elif op == "state":
                    code, out = 200, cereal.build_state()
                else:
                    code, out = 404, {"error": "upstream companion_server not running"}

            reply = json.dumps({"id": req_id, "code": code, "body": out}, separators=(",", ":")).encode("utf-8")
            if req.get("z") == 1:  # asked for by screens that can read it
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


def serve_l2cap(psm: int, upstream: UpstreamHttp, cereal: CerealFallback) -> None:
    while True:
        srv = None
        try:
            srv = bind_le_l2cap(psm)
            print(f"[bp-bt] listening on BLE L2CAP CoC PSM 0x{psm:04x} ({psm}) (upstream={upstream.base})", flush=True)
            while True:
                conn, peer = srv.accept()
                threading.Thread(target=handle_client, args=(conn, peer, upstream, cereal), daemon=True).start()
        except OSError as exc:
            print(f"[bp-bt] waiting for BLE adapter ({exc})", flush=True)
            time.sleep(3.0)
        finally:
            if srv is not None:
                srv.close()


def serve_tcp(port: int, upstream: UpstreamHttp, cereal: CerealFallback) -> None:
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(2)
    print(f"[bp-rfcomm] TCP bench mode on 127.0.0.1:{port} (upstream={upstream.base})", flush=True)
    try:
        while True:
            conn, peer = srv.accept()
            threading.Thread(target=handle_client, args=(conn, peer, upstream, cereal), daemon=True).start()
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
    return ok, {
        "bridge_version": BRIDGE_VERSION,
        "python_version": f"{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}",
        "python_ok": py_ok,
        "af_bluetooth": bt_api,
        "l2cap_socket_ok": l2cap_sock,
        "l2cap_error": l2cap_err,
        "cereal_available": cereal_ok,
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
    args = p.parse_args()

    if args.version:
        print(BRIDGE_VERSION)
        return 0
    if args.self_check:
        ok, info = self_check(args.upstream)
        print(json.dumps(info, separators=(",", ":")))
        return 0 if ok else 3

    psm = args.psm if args.psm >= 0x80 else DEFAULT_PSM
    upstream = UpstreamHttp(args.upstream)
    cereal = CerealFallback()
    if args.tcp:
        serve_tcp(args.tcp, upstream, cereal)
    else:
        serve_l2cap(psm, upstream, cereal)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
