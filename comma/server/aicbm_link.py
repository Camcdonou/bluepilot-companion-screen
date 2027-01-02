"""The companion's own connection to A-ICBM (BluePilot 8). It runs inside A-ICBM, which only calls attach() and step().

A-ICBM itself has no way for another program to watch or steer it, so this file brings both:
  state    what A-ICBM is doing, 4 times a second, as JSON for companion_server.py (--state)
  control  the server's requests (--control): pause, features, Auto Speed offset, cruise speed
  extras   what the USB adapter hears about tires, hybrid battery and engine heat, the truck's light sensor, and auto_eco.py

aicbm_link.patch adds the three calls to BluePilot's own files; ../install.sh puts both on the comma.
Features and the offset are A-ICBM's own settings: they are changed there, and A-ICBM's own rules decide when they apply.
Nothing here may ever stop A-ICBM: every call from it catches everything.
"""
from __future__ import annotations

import json
import os
import runpy
import time
from typing import Any

STATE, CONTROL = "/dev/shm/companion_state.json", "/dev/shm/companion_control.json"  # as companion_server.py
STATE_EVERY_S, CONTROL_EVERY_S = 0.25, 0.1
PRESET_EXPIRY_S = 180.0
CRUISE_MPH_MAX = 85
OFFSET_RANGE = (-5, 15)
LIGHT_ADDR = 0x3B3                                                 # on the comma's own wires
SCREEN_ADDRS = frozenset({0x07B, 0x156, 0x24C, 0x3B5, 0x081})     # on the USB adapter's; 0x081 is for auto_eco.py

# As companion_server.py names them -> (switch in A-ICBM's config, its param or None)
FEATURES: dict[str, tuple[str | None, str | None]] = {
    "leadPrebrake": ("enable_lead_prebrake", "AicbmLeadPrebrake"),
    "antiSurge": ("enable_antisurge", "AicbmAntiSurge"),
    "vtsc": ("enable_vtsc", None),
    "mtsc": ("enable_mtsc", None),
    "autospeed": ("enable_autospeed", "AicbmAutospeed"),
    "autospeedModel": ("enable_autospeed_model", "AicbmAutospeedModel"),
    "sla": (None, None),
    "alphaHint": (None, None),
    "autoResume": ("enable_auto_resume", "AicbmAutoResume"),
    "savedRestore": ("enable_saved_restore", "AicbmSavedRestore"),
    "dynamicGap": ("enable_dynamic_gap", "AicbmDynamicGap"),
}
CURVES = {"vtsc": "sccVision", "mtsc": "sccMap"}


def rounded(x: float | None, nd: int = 1) -> float | None:
    return None if x is None or x != x or abs(x) == float("inf") else round(float(x), nd)


class Link:
    def __init__(self, runtime: Any, reader: Any, link: Any, auto_eco: str = "", files: tuple[str, str] | None = None):
        from bluepilot.aicbm import car_data, config, curves, links

        self.config, self.car_data, self.curves = config, car_data, curves
        self.runtime, self.reader, self.link = runtime, reader, link
        self.state_path, self.control_path = files or (STATE, CONTROL)
        self.start_t = time.monotonic()
        # A-ICBM starts over after its adapter was unplugged, and this with it: what the driver asked for must outlast that
        self.kept = links.__dict__.setdefault("companion_kept", {"paused": False})
        self.preset: tuple[int, float] | None = None  # a cruise speed picked while cruise is off, and when
        self.seq, self.last = 0, None
        self.errors = 0
        self.recent: list[dict[str, Any]] = []
        self._sent: tuple[bool, str] | None = None
        self._light: tuple[float, int | None] = (-1e9, None)
        self._state_t = self._control_t = -1e9
        self._control_was: tuple[int, int] | None = None  # the request file as last read
        try:
            os.unlink(self.control_path)  # a request from before this start
        except OSError:
            pass
        self.auto_eco = None
        if auto_eco and hasattr(link, "fd") and os.path.exists(auto_eco):
            self.auto_eco = self._guard(lambda: runpy.run_path(auto_eco)["AutoEco"](car_data.messaging))
        self._hook(links)  # last: from here on it is connected

    @property
    def paused(self) -> bool:
        return self.kept["paused"]

    @paused.setter
    def paused(self, on: bool) -> None:
        self.kept["paused"] = on

    # ---- getting in

    def _hook(self, links: Any) -> None:
        me, link, runtime = self, self.link, self.runtime
        link.for_screen = {}
        parse = getattr(links.parse_slcan_line, "original", links.parse_slcan_line)

        def parse_and_keep(line: bytes) -> tuple[int, bytes] | None:
            parsed = parse(line)
            if parsed and parsed[0] in SCREEN_ADDRS:
                link.for_screen[parsed[0]] = (time.monotonic(), parsed[1])
            return parsed
        parse_and_keep.original = parse
        links.parse_slcan_line = parse_and_keep

        send = link.send_button

        def send_and_note(*args: Any, **kwargs: Any) -> tuple[bool, str, list[str]]:
            done = send(*args, **kwargs)
            me._sent = done[0], done[1]
            return done
        link.send_button = send_and_note

        class LinkedRuntime(type(runtime)):  # type: ignore[misc]
            @property
            def quiet_reason(self) -> str | None:
                return super().quiet_reason or ("paused" if me.paused else None)

            def poll(self, snap: Any) -> list[dict[str, Any]]:
                events = super().poll(snap)
                if any(ev["event"] == "car" for ev in events):
                    me.preset = None
                return events + me._guard(me.control, snap, default=[])

            def step(self, snap: Any) -> Any:
                me._guard(me.use_preset, snap)
                return super().step(snap)
        runtime.__class__ = LinkedRuntime

    def _guard(self, call: Any, *args: Any, default: Any = None) -> Any:
        try:
            return call(*args)
        except Exception as exc:
            self.errors += 1
            if self.errors <= 5:
                print(f"[COMPANION] {getattr(call, '__name__', call)}: {type(exc).__name__}: {exc}", flush=True)
            return default

    # ---- every loop of A-ICBM

    def step(self, snap: Any, cmd: Any) -> None:
        self._guard(self._listen, snap)
        if self.auto_eco is not None:
            known = snap.car_data_valid
            self._guard(self.auto_eco.step, snap.now, self.link, self.runtime.quiet_reason is None, snap.v_ego_ms if known else None)
        sent, self._sent = self._sent, None
        if sent is not None:
            self.recent.insert(0, {
                "t": round(snap.now - self.start_t, 2), "button": cmd.button, "ok": sent[0], "info": sent[1],
                "cluster_mph": snap.cluster_mph, "target_mph": cmd.target_mph, "source": cmd.source, "reason": cmd.reason,
            })
            del self.recent[8:]
        if snap.now - self._state_t >= STATE_EVERY_S:
            self._state_t = snap.now
            self._guard(self._write, snap, cmd)

    def _listen(self, snap: Any) -> None:
        sm = self.reader.sm
        if sm.updated.get("can"):
            for frame in sm["can"]:
                if frame.address == LIGHT_ADDR and frame.src == 0:
                    dat = bytes(frame.dat)
                    self._light = snap.now, dat[5] if len(dat) >= 6 and dat[5] <= 5 else None

    def _write(self, snap: Any, cmd: Any) -> None:
        tmp = f"{self.state_path}.tmp"
        with open(tmp, "w", encoding="utf-8") as fp:
            json.dump(self.state(snap, cmd), fp, separators=(",", ":"))
        os.replace(tmp, self.state_path)

    # ---- control

    def use_preset(self, snap: Any) -> None:
        """The speed picked at a light becomes the saved speed on the first engaged tick."""
        if self.preset is None:
            return
        if snap.now - self.preset[1] > PRESET_EXPIRY_S:
            self.preset = None
            return
        hits, sched = snap.physical_rx_buttons, self.runtime.scheduler
        if hits:
            if "cancel" in hits or ("btn_on_off" in hits and snap.cruise_enabled):
                self.preset = None
            return
        if (self.runtime.quiet_reason is None and snap.cruise_enabled and snap.op_engaged and snap.car_data_valid
                and snap.cluster_mph >= sched.cfg.floor_mph and not snap.brake_pressed and not snap.gas_pressed
                and sched.v_cruise_saved_mph is None):
            sched.v_cruise_saved_mph, sched.saved_src = self.preset[0], "control"
            sched.last_cluster_mph = snap.cluster_mph
            sched._sync_saved_mode = None  # the button that engaged it must not replace the picked speed
            sched.memory.forget("pending_cruise_preset")
            self.preset = None

    def control(self, snap: Any) -> list[dict[str, Any]]:
        if snap.now - self._control_t < CONTROL_EVERY_S:
            return []
        self._control_t = snap.now
        try:
            file = os.stat(self.control_path)  # the server puts a new file there for every request
            if (file.st_ino, file.st_mtime_ns) == self._control_was:
                return []
            self._control_was = file.st_ino, file.st_mtime_ns
            with open(self.control_path, encoding="utf-8") as fp:
                req = json.load(fp)
            seq = int(req.get("seq", 0) or 0)
        except (OSError, ValueError, AttributeError):
            return []
        if seq <= self.seq:
            return []
        self.seq = seq  # first: a request that fails is not tried again
        events, sync = self.apply(req, snap), self.runtime.params_sync
        sync._next_poll_t = -1e9  # look at the settings now, not in a second
        self._state_t = -1e9  # and tell the screen right away
        return events + sync.poll(snap, self.runtime)

    def _blocked(self) -> str | None:
        reason = self.runtime.quiet_reason
        return {"paused": "A-ICBM is paused", "dashcam": "dashcam lock is active", "aicbm_disabled": "A-ICBM is disabled",
                "car_not_supported": "A-ICBM needs a Ford on its own ACC"}.get(reason, reason) if reason else None

    def apply(self, req: dict[str, Any], snap: Any) -> list[dict[str, Any]]:
        yes: list[str] = []
        no: list[dict[str, str]] = []

        def refuse(name: str, why: str) -> None:
            no.append({"name": name, "why": why})
        runtime, params = self.runtime, self.runtime.params_sync.params
        stopped = runtime.can_enable(snap)

        if "paused" in req and bool(req["paused"]) != self.paused:
            if req["paused"]:
                self.paused = True
                yes.append("pause")
            elif stopped:
                self.paused = False
                runtime.start_fresh()
                yes.append("resume")
            else:
                refuse("resume", "cruise is on: resume with cruise off or stopped")

        features = req.get("features")
        for name, want in (features.items() if isinstance(features, dict) else ()):
            switch, param = FEATURES.get(name, (None, None))
            if switch is None:
                refuse(str(name)[:40], "not available")
            elif want is getattr(runtime.cfg, switch) and name not in runtime.params_sync.pending_features:
                continue
            elif want and name != "autospeed" and not stopped:
                refuse(name, "cruise is on: turn on with cruise off or stopped")
            else:
                if param is not None:
                    params.put_bool(param, bool(want), block=True)
                else:  # the curves have no setting of A-ICBM's own: this lasts until it starts again
                    setattr(runtime.cfg, switch, bool(want))
                    runtime.scheduler.arbitrator.curves.reset()
                    if not want:
                        runtime.scheduler.feature_off(CURVES[name], snap)
                yes.append(f"{name}:{'on' if want else 'off'}")

        blocked = self._blocked()
        if "cruise_mph" in req:
            mph = req["cruise_mph"]
            if not isinstance(mph, int) or isinstance(mph, bool):
                refuse("cruise", "cruise_mph must be an integer")
            elif blocked:
                refuse("cruise", blocked)
            elif not runtime.cfg.floor_mph <= mph <= CRUISE_MPH_MAX:
                refuse("cruise", f"must be {runtime.cfg.floor_mph} to {CRUISE_MPH_MAX} mph")
            else:
                self._cruise(mph, snap)
                yes.append(f"cruise:{mph}")
        if "autospeed_offset_mph" in req:
            offset = req["autospeed_offset_mph"]
            if not isinstance(offset, int) or isinstance(offset, bool):
                refuse("autospeed_offset", "autospeed_offset_mph must be an integer")
            elif blocked:
                refuse("autospeed_offset", blocked)
            elif runtime.cfg.autospeed_road_offsets_mph is not None:
                refuse("autospeed_offset", "street and highway offsets are on: change them in sunnylink")
            elif not OFFSET_RANGE[0] <= offset <= OFFSET_RANGE[1]:
                refuse("autospeed_offset", f"offset must be {OFFSET_RANGE[0]} to +{OFFSET_RANGE[1]} mph")
            else:
                params.put("AicbmAutospeedOffset", offset, block=True)
                yes.append(f"offset:{offset:+d}")

        self.last = {"seq": self.seq, "accepted": yes, "rejected": no}
        return [{"event": "control", **self.last, "paused": self.paused, "cruise": snap.cruise_enabled, "cluster_mph": snap.cluster_mph}]

    def _cruise(self, mph: int, snap: Any) -> None:
        sched = self.runtime.scheduler
        if not snap.cruise_enabled:
            self.preset = mph, snap.now
            return
        self.preset = None
        sched.v_cruise_saved_mph, sched.saved_src = mph, "control"
        if sched.hold_target_mph is not None and mph < sched.hold_target_mph:
            sched.hold_target_mph = mph
        elif sched.arbitrator.auto_speed.active and mph > (sched.hold_target_mph or 0):
            sched.arbitrator.auto_speed.driver_floor_mph = sched.hold_target_mph = mph
        if mph < snap.cluster_mph:
            sched.override_slowdown_event = False

    # ---- state

    def _auto_speed(self, snap: Any, cmd: Any, saved_mph: int) -> dict[str, Any]:
        cfg = self.runtime.cfg
        limit = snap.speed_limit_mph if snap.speed_limit_valid and snap.speed_limit_mph > 0 else None
        offset = cfg.limit_offset_for(limit or 0)
        mph, why = None, None
        if cfg.enable_autospeed and cmd.source == "autospeed":
            mph, why = cmd.target_mph, "slowing for road"
        elif cfg.enable_autospeed and limit is not None:
            mph, why = max(cfg.floor_mph, min(CRUISE_MPH_MAX, limit + offset)), f"{limit} limit {offset:+d}"
        elif cfg.enable_autospeed:
            mph = saved_mph if saved_mph > 0 else None
            why = f"no limit · holding {mph}" if mph is not None else "waiting for speed limit"
        return {"mph": mph, "offset_mph": offset, "limit_mph": limit, "why": why, "next": None}

    def state(self, snap: Any, cmd: Any) -> dict[str, Any]:
        runtime, sched, mph = self.runtime, self.runtime.scheduler, self.config.MS_TO_MPH
        cfg, dec, sync, unset = runtime.cfg, sched.last_decision, runtime.params_sync, self.config.V_UNSET_MS
        preset = self.preset[0] if self.preset is not None and not snap.cruise_enabled else None
        saved_mph = preset if preset is not None else cmd.saved_mph
        on = {name: bool(switch and getattr(cfg, switch)) for name, (switch, _) in FEATURES.items()}
        vision, road = snap.scc_vision_v_target_ms, snap.scc_map_v_target_ms
        probe = dec.candidate if dec is not None else None
        car = self.reader.sm["carState"]
        return {
            "hs2": {f"{addr:03X}": dat.hex() for addr, (t, dat) in self.link.for_screen.items() if time.monotonic() - t < 5.0},
            "t": round(snap.now - self.start_t, 2),
            "wall": round(time.time(), 2),
            "mode": "live-tx",
            "features": on,
            "engaged": snap.cruise_enabled,
            "available": snap.cruise_available,
            "v_mph": rounded(snap.v_ego_ms * mph),
            "cluster_mph": snap.cluster_mph,
            "saved_mph": saved_mph,
            "saved_src": "preset" if preset is not None else sched.saved_src,
            "target_mph": cmd.target_mph,
            "source": cmd.source,
            "reason": cmd.reason,
            "auto_speed": self._auto_speed(snap, cmd, saved_mph),
            "decision": None if dec is None else {
                "target_mph": dec.target_mph, "source": dec.source, "reduction_active": dec.reduction_active,
                "reason": dec.reason, "ttc_s": rounded(dec.ttc_s), "v_rel_ms": rounded(dec.v_rel_ms, 2),
            },
            "lead": None if not (snap.lead_status and snap.lead_d_rel_m < 250.0) else {
                "d_m": rounded(snap.lead_d_rel_m), "v_mph": rounded(snap.lead_v_ms * mph),
            },
            "hold_target_mph": sched.hold_target_mph,
            "hold_source": sched.hold_source,
            "pending_dec": sched.pending_dec,
            "pending_inc": sched.pending_inc,
            "ack_stalled": sched.ack_stalled,
            "driver_yield_s": rounded(max(0.0, sched.driver_yield_until - snap.now)),
            "blinker": "L" if snap.left_blinker else ("R" if snap.right_blinker else ""),
            "gas": snap.gas_pressed,
            "brake": snap.brake_pressed,
            "standstill": snap.standstill,
            "lat_accel": rounded(snap.lat_accel_ms2, 2),
            "gap_bars": snap.gap_bars,
            "gap_desired": runtime.gap_ctrl.desired_bar,
            "driver_buttons": list(snap.physical_rx_buttons),
            "tx_count": self.link.tx_count,
            "recent": self.recent,
            "a_ego": rounded(car.aEgo, 2) if snap.car_data_valid else None,
            "curve": {
                "vision_on": snap.scc_vision_enabled, "vision_active": snap.scc_vision_active,
                "vision_mph": rounded(vision * mph) if vision < unset else None,
                # the speed A-ICBM slows to; vision_mph is sunnypilot's own
                "vision_used_mph": rounded(self.curves.vision_curve_speed(snap, cfg.curve_amount) * mph) if vision < unset else None,
                "map_on": snap.scc_map_enabled, "map_active": snap.scc_map_active,
                "map_mph": rounded(road * mph) if road < unset else None,
            },
            "prebrake": None if not probe else {"a_req": probe.get("a_req"), "suppressed": probe.get("suppressed")},
            "light": self._light[1] if snap.now - self._light[0] <= 10.0 else None,
            "auto_eco": getattr(self.auto_eco, "note", None),
            "control": {
                "enabled": True,
                "paused": self.paused,
                "dashcam": runtime.dashcam_lock.dashcam,
                "dashcam_waiting": runtime.dashcam_lock.waiting,
                "aicbm_enabled": sync.enabled,
                "aicbm_waiting": sync.waiting_enable,
                "seq": self.seq,
                "can_enable": runtime.can_enable(snap),
                "features": {name: {"on": on[name], "available": switch is not None} for name, (switch, _) in FEATURES.items()},
                "last": self.last,
            },
        }


def attach(runtime: Any, reader: Any, link: Any, auto_eco: str = "") -> Link | None:
    """Called by A-ICBM once it is set up. None if this file and that A-ICBM don't go together: it then runs without it."""
    try:
        return Link(runtime, reader, link, auto_eco)
    except Exception as exc:
        print(f"[COMPANION] not connected: {type(exc).__name__}: {exc}", flush=True)
        return None
