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
import atexit
import json
import math
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
from typing import Any

BRIDGE_VERSION = "0.4.3"
MIN_PYTHON = (3, 8)
MS_TO_MPH = 2.2369362920544
DEFAULT_CHANNEL = 22
DEFAULT_UPSTREAM = "http://127.0.0.1:8099"
SOL_BLUETOOTH = 274
BT_SECURITY = 4
BT_SECURITY_LOW = 1
BPRF_ADV_INSTANCE = 2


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
    print(f"[bp-rfcomm] client connected: {peer}", flush=True)
    conn.settimeout(10.0)
    buf = b""
    try:
        while True:
            while b"\n" not in buf:
                chunk = conn.recv(8192)
                if not chunk:
                    return
                buf += chunk
                if len(buf) > 65536:
                    return
            line, buf = buf.split(b"\n", 1)
            if not line.strip():
                continue
            try:
                req = json.loads(line.decode("utf-8"))
                req_id = int(req.get("id", 0))
                op = str(req.get("op", ""))
                body = req.get("body") if isinstance(req.get("body"), dict) else None
            except Exception:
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

            reply = json.dumps({"id": req_id, "code": code, "body": out}, separators=(",", ":")).encode("utf-8") + b"\n"
            conn.sendall(reply)
    except OSError:
        pass
    finally:
        conn.close()
        print(f"[bp-rfcomm] client disconnected: {peer}", flush=True)


def read_hci_mac(hci: str = "hci0") -> str:
    # 1. hciconfig hci0 -> "BD Address: 02:00:4E:E5:9E:B3"
    try:
        out = subprocess.run(["hciconfig", hci], capture_output=True, text=True, timeout=2, check=False).stdout or ""
        m = re.search(r"BD Address:\s*([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})", out)
        if m:
            return m.group(1).upper()
    except OSError:
        pass
    # 2. btmgmt --index 0 info -> "addr 02:00:4E:E5:9E:B3"
    try:
        idx = hci[3:] if hci.startswith("hci") and hci[3:].isdigit() else "0"
        out = subprocess.run(["btmgmt", "--index", idx, "info"], capture_output=True, text=True, timeout=2, check=False).stdout or ""
        m = re.search(r"\baddr\s+([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2}){5})", out)
        if m:
            return m.group(1).upper()
    except OSError:
        pass
    # 3. Fallback: sysfs (some newer kernels)
    try:
        mac = open(f"/sys/class/bluetooth/{hci}/address").read().strip().upper()
        if re.match(r"^([0-9A-F]{2}:){5}[0-9A-F]{2}$", mac):
            return mac
    except OSError:
        pass
    return ""


def build_bprf_adv_hex(mac: str) -> str:
    """Build 14-byte BLE Manufacturer Specific Data AD element carrying 'BPRF' + 6-byte BR/EDR MAC."""
    raw = mac.replace(":", "").lower()
    if not re.match(r"^[0-9a-f]{12}$", raw):
        return ""
    # 0x0d (len 13) | 0xff (Manufacturer Data) | 0xffff (Company ID) | "BPRF" (42505246) | 6-byte MAC
    return "0dffffff42505246" + raw


def ensure_bt_connectable_and_beacon() -> str:
    """Enable BR/EDR Page Scan (pscan) and publish the silent BPRF BLE beacon with our real BR/EDR MAC."""
    mac = read_hci_mac("hci0")
    if not mac:
        return ""
    # Allow incoming Classic RFCOMM connections (connectable, NOT discoverable)
    subprocess.run(["btmgmt", "--index", "0", "connectable", "on"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    subprocess.run(["hciconfig", "hci0", "pscan"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    # Register silent LE broadcast instance 2 (-g general-discoverable, non-connectable, no LocalName)
    # carrying our static BR/EDR MAC (17 bytes total <= 31-byte limit; leaves BP8 instance 1 untouched)
    ad_hex = build_bprf_adv_hex(mac)
    if ad_hex:
        subprocess.run(
            ["btmgmt", "--index", "0", "add-adv", "-g", "-d", ad_hex, str(BPRF_ADV_INSTANCE)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
        )
    return mac


def remove_bprf_beacon() -> None:
    subprocess.run(
        ["btmgmt", "--index", "0", "rm-adv", str(BPRF_ADV_INSTANCE)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
    )


def serve_rfcomm(channel: int, upstream: UpstreamHttp, cereal: CerealFallback) -> None:
    atexit.register(remove_bprf_beacon)

    def beacon_watchdog() -> None:
        while True:
            ensure_bt_connectable_and_beacon()
            time.sleep(10.0)

    threading.Thread(target=beacon_watchdog, daemon=True).start()

    while True:
        srv = None
        try:
            mac = ensure_bt_connectable_and_beacon()
            srv = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
            try:
                srv.setsockopt(SOL_BLUETOOTH, BT_SECURITY, struct.pack("BB", BT_SECURITY_LOW, 0))
            except OSError:
                pass
            srv.bind((socket.BDADDR_ANY, channel))
            srv.listen(2)
            print(f"[bp-rfcomm] listening on Bluetooth RFCOMM channel {channel} (mac={mac or '?'}, upstream={upstream.base})", flush=True)
            while True:
                conn, peer = srv.accept()
                threading.Thread(target=handle_client, args=(conn, peer, upstream, cereal), daemon=True).start()
        except OSError as exc:
            print(f"[bp-rfcomm] waiting for Bluetooth adapter ({exc})", flush=True)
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
    bt_api = hasattr(socket, "AF_BLUETOOTH") and hasattr(socket, "BTPROTO_RFCOMM")
    rfcomm_sock = False
    rfcomm_err = ""
    if bt_api:
        try:
            s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
            s.close()
            rfcomm_sock = True
        except OSError as exc:
            rfcomm_err = str(exc)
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
    ok = py_ok and bt_api and (rfcomm_sock or os.environ.get("BP_ALLOW_NO_BT_SOCKET") == "1")
    return ok, {
        "bridge_version": BRIDGE_VERSION,
        "python_version": f"{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}",
        "python_ok": py_ok,
        "af_bluetooth": bt_api,
        "rfcomm_socket_ok": rfcomm_sock,
        "rfcomm_error": rfcomm_err,
        "cereal_available": cereal_ok,
        "upstream_reachable": upstream_ok,
        "compatible": ok,
    }


def main() -> int:
    p = argparse.ArgumentParser(description="BluePilot Companion Bluetooth RFCOMM bridge")
    p.add_argument("--channel", type=int, default=DEFAULT_CHANNEL, help="RFCOMM channel (default: 22)")
    p.add_argument("--upstream", default=DEFAULT_UPSTREAM, help="Local companion HTTP URL (default: http://127.0.0.1:8099)")
    p.add_argument("--tcp", type=int, default=0, help="Bench-test over localhost TCP instead of RFCOMM")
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

    upstream = UpstreamHttp(args.upstream)
    cereal = CerealFallback()
    if args.tcp:
        serve_tcp(args.tcp, upstream, cereal)
    else:
        serve_rfcomm(args.channel, upstream, cereal)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
