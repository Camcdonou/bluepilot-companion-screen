#!/usr/bin/env python3
"""Stands in for the comma, to try Tiny Tina without a truck. Answers GET /state like companion_server.py does.

    python3 stand_in.py [--port 8099] [--beacon] [--loop] [--reverse] [--off] [--alerts] [--behind]

A drive of 40 seconds: a straight, a curve to the right, a slower car, someone in the blind spot after dark, then no
answers for 4 seconds, and in the end a comma whose A-ICBM has stopped. --beacon also tells the network it is here;
leave it out when the real comma is on the same network. --reverse backs up for 14 seconds first.
--off has sunnypilot turned off, for the simple screen. --alerts shows BluePilot's alerts one after another, each for 4 seconds.
--behind stands at a light where someone comes too close, then pulls away: 4 seconds for each step.
"""
import argparse
import http.server
import json
import math
import socket
import threading
import time

START = time.monotonic()
MS = 0.44704
CURVE_AT, CURVE_LONG, CURVE_R = 230.0, 110.0, 120.0


def driven(t):  # metres and mph after t seconds: 48, down to 38 for the curve, back up, 30 behind the slower car
    points = ((0, 48), (6, 48), (11, 38), (17, 38), (21, 48), (24, 48), (27, 32), (60, 32))
    def speed(x):
        for (a, v), (b, w) in zip(points, points[1:]):
            if a <= x <= b:
                return v + (w - v) * (x - a) / (b - a)
        return points[-1][1]
    return sum(speed(i / 20) * MS / 20 for i in range(int(t * 20))), speed(t)


def ahead(at, reach=100, step=4):  # the road in front of the truck: metres ahead, metres to the right
    out, heading, side = [], 0.0, 0.0
    for x in range(0, reach + 1):
        if x % step == 0:
            out.append((float(x), side))
        s = at + x
        ease = max(0.0, min(1.0, (s - CURVE_AT) / 30, (CURVE_AT + CURVE_LONG - s) / 30))
        heading += ease / CURVE_R
        side += heading
    return out


def state(t):
    at, mph = driven(t)
    way = ahead(at)
    line = lambda right: [[x, round(y + right, 2)] for x, y in way]
    curve, car = 5 <= t < 18, 24 <= t < 34
    source, reason = ("sccVision", "dec_pacing") if curve else ("leadPrebrake", "recovery_dwell") if car else ("cruise", "on_target")
    return {
        "t": round(t, 2), "engaged": True, "available": True, "v_mph": round(mph, 1), "cluster_mph": 48, "saved_mph": 48,
        "saved_src": "engage", "target_mph": 38 if curve else 32 if car else 48, "source": source, "reason": reason,
        "auto_speed": {"mph": 48, "offset_mph": 3, "limit_mph": 45, "why": "", "next": None},
        "lead": {"d_m": round(max(24.0, 90 - (t - 22) * 11), 1), "v_mph": 32.0} if 22 <= t < 36 else None,
        "blinker": "", "gas": False, "brake": False, "standstill": False, "a_ego": -0.9 if 6 < t < 11 or 24 < t < 27 else 0.1,
        "blind_spot": "R" if 29 <= t < 31 else "", "light": 5 if t < 18 else 0,
        "control": {"enabled": True, "paused": False, "aicbm_enabled": True, "features": {"autospeed": {"on": True, "available": True}}},
        "speed_limit": {"mph": 45, "valid": True, "source": "map", "ahead_mph": None, "ahead_m": None},
        "model": {"path": line(0), "lanes": [{"p": 0.3, "pts": line(-5.5)}, {"p": 0.97, "pts": line(-1.85)}, {"p": 0.95, "pts": line(1.85)}, {"p": 0.05, "pts": line(5.5)}],
                  "edges": [line(-6.2), line(6)], "leads": [], "curve_lat": 0.0, "desired_accel": -1.0 if 5.5 < t < 11 or 24 < t < 27 else 0.2},
        "map": {"road": "Main St", "lanes": 4, "one_way": False, "big": False, "age_s": 0.1, "streets": [],
                "curve": {"in_m": round(CURVE_AT - at), "side": "R", "mph": 40} if at < CURVE_AT - 15 else None},
        # as from a comma whose A-ICBM doesn't pass the USB adapter's readings on: no tires, hybrid battery or engine heat
        "truck": None if t < 2 else {"rpm": 0 if t < 17 else 1650, "fuel_pct": 71.3, "outside_c": 4.5, "cabin_c": 21.0, "wheel_kw": -9.0 if 6 < t < 11 or 24 < t < 27 else 8.5,
                 "open": ["tailgate"] if t > 36 else [], "accel": -0.9 if 6 < t < 11 or 24 < t < 27 else 0.1, "accel_left": -2.0 if curve else 0.0, "pedal_pct": 12.0,
                 "brake_pedal": False, "brake_nm": 0, "awd_nm": 40 if t > 17 else 0, "mode": "Eco", "wheels": [60.0, 60.1, 60.0, 59.9], "odo_km": 12345, "clock": [18, 5],
                 "hv_soc_pct": None, "hv_kw": None, "coolant_c": None, "tires_kpa": None},
        "steer_deg": -24.0 if curve else 0.5,
        "plan": {"a_target": 0.0, "source": "e2e", "should_stop": False, "model_v_mph": round(driven(t + 2)[1], 1)},
    }


def backing(t):  # past something on the left, then someone drives by
    gap = round(15 - 13 * max(0, min(1, (t - 3) / 4))) if t < 8 else 15
    return {**state(0), "engaged": False, "v_mph": 2.0 if t < 7 else 0.0, "target_mph": 0, "lead": None, "speed_limit": {"mph": None, "valid": False},
            "gear": "reverse", "steer_deg": round(-420 * min(1, t / 3), 1),
            "behind": {"near": [gap if gap < 5 else 15, gap if gap < 12 else 15, 15, 15] if t > 0.5 else None, "cross": "R" if t > 9 else ""}}


SAYS = [  # title, detail, status, size, event; then which way the lane change goes, and how far it is
    ("Pay Attention", "", "normal", "small", "driverDistracted1"), ("Pay Attention", "Driver Distracted", "prompt", "mid", "driverDistracted2"),
    ("DISENGAGE IMMEDIATELY", "Driver Distracted", "critical", "full", "driverDistracted3"), ("TAKE CONTROL IMMEDIATELY", "Steering Temporarily Unavailable", "prompt", "full", "steerTempUnavailable"),
    ("BRAKE!", "Risk of Collision", "critical", "full", "fcw"), ("Press Resume to Exit Standstill", "", "prompt", "small", "resumeRequired"),
    ("Lane Change Unavailable: Road Edge", "", "prompt", "small", "laneChangeRoadEdge"), ("Steer Left to Start Lane Change Once Safe", "", "normal", "small", "preLaneChangeLeft", "left", "preLaneChange"),
    ("Car Detected in Blindspot", "", "prompt", "small", "laneChangeBlocked", "left", "preLaneChange"), ("Changing Lanes", "", "normal", "small", "laneChange", "left", "laneChangeStarting"),
    ("Lane Departure Detected", "", "prompt", "small", "ldw"), ("Take Control", "Turn Exceeds Steering Limit", "prompt", "mid", "steerSaturated"),
]


def alerted(t):
    k = int(t / 4) % (len(SAYS) + 2)
    if k >= len(SAYS):
        return {**state(1), "notice": ("greenLight", "leadDepart")[k - len(SAYS)]}
    title, detail, status, size, event, *lane = SAYS[k]
    return {**state(1), "alert": {"title": title, "detail": detail, "status": status, "size": size, "event": event},
            "blind_spot": "L" if lane and event == "laneChangeBlocked" else "", "lane_change": {"to": lane[0], "state": lane[1]} if lane else None}


BEHIND = [  # mph, what the rear sensors say (None: off, as above 12 mph), and what else is different
    (0, [15, 15, 15, 15], {}), (0, [15, 9, 15, 15], {}), (0, [15, 5, 7, 15], {}), (0, [15, 15, 1, 3], {}),
    (0, [15, 5, 7, 15], {"notice": "greenLight"}), (0, [15, 5, 7, 15], {"source": "leadPrebrake", "lead": {"d_m": 24, "v_mph": 0}}),
    (0, [15, 5, 7, 15], {"gear": "park"}), (6, [15, 15, 9, 15], {"gear": "drive", "light": 0}), (20, None, {"light": 0}),
]


def followed(t):
    mph, near, other = BEHIND[int(t / 4) % len(BEHIND)]
    if near and t % 1 < 0.3 and t % 4 > 1:
        near = [15] * 4  # they drop out for a moment now and then
    return {**state(1), "v_mph": mph, "gear": "drive", "target_mph": 48, "behind": {"near": near, "cross": ""} if near else None,
            "map": None, **other}


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        t = time.monotonic() - START
        if self.server.loop:
            t %= 62 if self.server.reverse else 48
        if 34 <= t < 38 and not self.server.reverse and not self.server.alerts and not self.server.behind:
            time.sleep(3)
            return
        now = state(t) if not self.server.reverse else backing(t) if t < 14 else state(t - 14)
        if self.server.alerts:
            now = alerted(t)
        if self.server.behind:
            now = followed(t)
        if self.server.off:
            now = {**now, "engaged": False, "target_mph": 0, "source": "cruise", "control": {**now["control"], "dashcam": True}}
        gone = t >= (54 if self.server.reverse else 40) and not self.server.alerts and not self.server.behind
        body = json.dumps({"state": None if gone else now, "age_s": 1e9 if gone else 0.1, "stale_s": 2.0, "control_ok": True}).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *_):
        pass


if __name__ == "__main__":
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--port", type=int, default=8099)
    a.add_argument("--beacon", action="store_true")
    a.add_argument("--loop", action="store_true", help="start over after 48 seconds")
    a.add_argument("--reverse", action="store_true")
    a.add_argument("--off", action="store_true", help="sunnypilot is turned off")
    a.add_argument("--alerts", action="store_true", help="BluePilot's alerts, one after another")
    a.add_argument("--behind", action="store_true", help="someone close behind, at a light")
    a.add_argument("--stop-after", type=float, default=0, help="seconds; 0 runs until it is stopped")
    a = a.parse_args()
    server = http.server.ThreadingHTTPServer(("", a.port), Handler)
    server.daemon_threads, server.loop, server.reverse, server.off, server.alerts = True, a.loop, a.reverse, a.off, a.alerts
    server.behind = a.behind
    if a.beacon:
        def beacon():
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            while True:
                s.sendto(json.dumps({"type": "beacon", "proto": 2, "name": "stand-in", "http_port": a.port}).encode(), ("255.255.255.255", 48511))
                time.sleep(1)
        threading.Thread(target=beacon, daemon=True).start()
    if a.stop_after:
        threading.Timer(a.stop_after, server.shutdown).start()
    server.serve_forever()
