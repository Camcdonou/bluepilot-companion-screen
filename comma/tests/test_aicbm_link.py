"""aicbm_link.py inside the real A-ICBM, on a pretend adapter and a pretend truck. Needs a BluePilot 8 checkout with the link's
patch on it:
  BLUEPILOT=<checkout> PYTHONPATH=$BLUEPILOT $BLUEPILOT/.venv/bin/python comma/tests/test_aicbm_link.py
"""
import json
import os
import pathlib
import pty
import sys
import tempfile
import threading
import time
import unittest
from types import SimpleNamespace
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent.parent / "server"
sys.path.insert(0, str(HERE))

from bluepilot.aicbm import aicbm_daemon as d, availability, car_data, links, runtime  # noqa: E402
from opendbc.car.structs import car  # noqa: E402
from openpilot.common.params import Params  # noqa: E402

import companion_server as server  # noqa: E402

MPH = 0.44704
IDLE_083, IDLE_081, TIRES = bytes.fromhex("00e0000002980000"), bytes(8), bytes.fromhex("0102030405060708")


class TestLink(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = pathlib.Path(tmp.name)
        self.addCleanup(lambda: links.__dict__.pop("companion_kept", None))
        self.eco = None  # what auto_eco.py says, if not the usual
        self.params = Params(str(self.root / "params"))
        for key in ("AicbmEnabled",):
            self.params.put_bool(key, True, block=True)
        self.params.put("CarParams", car.CarParams.new_message(brand="ford").to_bytes(), block=True)
        self.files = str(self.root / "state.json"), str(self.root / "control.json")

    def drive(self, seconds, script=None, link_file=HERE / "aicbm_link.py"):
        """The real loop at 45 mph with a map curve asking for 35. `script(t, server's gate)` runs beside it."""
        off = SimpleNamespace(enabled=False, active=False, vTarget=255.0, currentLateralAccel=0.0, state="disabled", aTarget=0.0,
                              maxPredictedLateralAccel=0.0)
        bend = SimpleNamespace(enabled=True, active=True, vTarget=35 * MPH)
        no_limit = SimpleNamespace(speedLimitValid=False, speedLimit=0.0, speedLimitFinal=0.0, source="none")
        data = {
            "carState": SimpleNamespace(vEgo=45 * MPH, aEgo=0.5, standstill=False, gasPressed=False, brakePressed=False, leftBlinker=False, rightBlinker=False,
                                        cruiseState=SimpleNamespace(enabled=True, available=True, standstill=False, speedCluster=45 * MPH)),
            "carControl": SimpleNamespace(enabled=True, cruiseControl=SimpleNamespace(resume=False, cancel=False)),
            "can": [SimpleNamespace(address=0x3B3, src=0, dat=bytes.fromhex("4088c20c10010002"))],
            "longitudinalPlanSP": SimpleNamespace(smartCruiseControl=SimpleNamespace(map=bend, vision=off),
                                                  speedLimit=SimpleNamespace(resolver=no_limit)),
            "radarState": SimpleNamespace(leadOne=SimpleNamespace(present=False)),
        }

        class SM:
            def __init__(self, services):
                self.updated, self.valid = dict.fromkeys(services, True), dict.fromkeys(services, True)
                self.logMonoTime = {}

            def update(self, _):
                self.logMonoTime = dict.fromkeys(self.updated, int(time.monotonic() * 1e9))

            def __getitem__(self, name):
                return data[name]
        fake = SimpleNamespace(SubMaster=SM, log_from_bytes=runtime.messaging.log_from_bytes)
        master, slave = pty.openpty()
        os.set_blocking(master, False)
        got, stop = bytearray(), threading.Event()

        def truck():
            while not stop.is_set():
                for addr, dat in ((0x083, IDLE_083), (0x081, IDLE_081), (0x3B5, TIRES)):
                    os.write(master, links.format_slcan_tx(addr, dat))
                stop.wait(0.1)
                try:
                    got.extend(os.read(master, 65536))
                except BlockingIOError:
                    pass
        thread = threading.Thread(target=truck)
        eco = self.root / "auto_eco.py"
        eco.write_text("class AutoEco:\n    def __init__(self, m): self.n = 0\n    def step(self, now, link, sending, speed):\n"
                       f"        open({str(self.root / 'eco')!r}, 'w').write(f'{{sending}} {{sorted(link.for_screen)}}')\n")
        if self.eco is not None:
            eco.write_text(self.eco)
        args = d.build_arg_parser().parse_args(["--port", os.ttyname(slave), "--live-tx", "--confirm-tx", "--mtsc", "--no-dashcam-lock",
                                                "--tuning-file", "", "--log-dir", str(self.root / "logs")])
        source = pathlib.Path(link_file).read_text().replace("/dev/shm/companion_", f"{self.root}/") if link_file.exists() else None
        copy = self.root / "link.py"
        if source is not None:
            copy.write_text(source)
        loop_stop = threading.Event()
        try:
            with mock.patch.object(car_data, "messaging", fake), mock.patch.object(runtime, "messaging", fake), \
                    mock.patch.object(d, "COMPANION_LINK", str(copy)), mock.patch.object(d, "AUTO_ECO", str(eco)):
                thread.start()
                loop = threading.Thread(target=d.run_daemon, args=(args, loop_stop, self.params))
                loop.start()
                try:
                    if script is not None:
                        script()
                    else:
                        time.sleep(seconds)
                    self.assertTrue(loop.is_alive())
                finally:
                    loop_stop.set()
                    loop.join(3)
                self.assertFalse(loop.is_alive())
        finally:
            stop.set()
            thread.join()
            os.close(master)
            os.close(slave)
        return sum(1 for line in bytes(got).split(b"\r") if (f := links.parse_slcan_line(line)) and f[0] == 0x083 and f[1] != IDLE_083)

    def state(self):
        return server.read_state(self.files[0])["state"]

    def wait_for(self, what, seconds=4.0):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            s = self.state()
            if s and what(s):
                return s
            time.sleep(0.05)
        self.fail(f"never came: {self.state()}")

    def test_the_server_reads_it_and_its_requests_arrive(self):
        pin = self.root / "pin"
        pin.write_text("1234")
        gate = server.ControlGate(self.files[1], str(pin))

        def ask(**req):
            self.assertEqual(gate.handle(json.dumps({"pin": "1234", **req}).encode())[0], 202)

        def script():
            s = self.wait_for(lambda s: s["tx_count"] > 0)
            self.assertEqual((s["cluster_mph"], s["saved_mph"], s["source"], s["light"]), (45, 45, "sccMap", 1))
            self.assertEqual(s["hs2"]["3B5"], TIRES.hex())
            self.assertEqual(s["recent"][0]["button"], "set_dec")
            self.assertTrue(s["control"]["aicbm_enabled"])
            ask(paused=True)
            s = self.wait_for(lambda s: s["reason"] == "paused")
            sent = s["tx_count"]
            time.sleep(0.6)
            self.assertEqual(self.state()["tx_count"], sent)
            self.assertTrue((self.root / "eco").read_text().startswith("False"))  # auto_eco is held back too
            ask(paused=False)  # cruise is on
            self.wait_for(lambda s: s["control"]["last"]["rejected"])
            ask(features={"antiSurge": False}, autospeed_offset_mph=7)
            s = self.wait_for(lambda s: not s["features"]["antiSurge"])
            self.assertEqual(s["control"]["last"]["rejected"][0]["name"], "autospeed_offset")
            self.assertFalse(self.params.get_bool("AicbmAntiSurge"))  # so sunnylink shows it
        self.assertGreater(self.drive(0, script), 0)
        self.assertIn(str(0x081), (self.root / "eco").read_text())

    def test_a_tap_is_picked_up_right_away_and_told_at_once(self):
        pin = self.root / "pin"
        pin.write_text("1234")
        gate = server.ControlGate(self.files[1], str(pin))

        def script():
            self.wait_for(lambda s: s["tx_count"] > 0)
            took = []
            for paused in (True, True, True):
                time.sleep(0.37)
                code, said = gate.handle(json.dumps({"pin": "1234", "paused": paused}).encode())
                self.assertEqual(code, 202)
                at = time.monotonic()
                while ((self.state() or {}).get("control") or {}).get("last", {}) in (None, {}) or self.state()["control"]["last"]["seq"] != said["seq"]:
                    self.assertLess(time.monotonic() - at, 2)
                    time.sleep(0.005)
                took.append(time.monotonic() - at)
            self.assertLess(max(took), 0.3, took)
        self.drive(0, script)

    def test_a_broken_link_never_stops_aicbm(self):
        for text in ("raise RuntimeError('x')", "def attach(*a): return None", "import nothing_like_this"):
            broken = self.root / "broken.py"
            broken.write_text(text)
            self.assertGreater(self.drive(1.2, link_file=broken), 0)
        self.assertGreater(self.drive(1.2, link_file=self.root / "none.py"), 0)

    def test_a_pause_outlasts_an_unplugged_adapter(self):
        def pause():
            self.wait_for(lambda s: s["tx_count"] > 0)
            pathlib.Path(self.files[1]).write_text(json.dumps({"seq": 1, "paused": True}))
            self.wait_for(lambda s: s["reason"] == "paused")
        self.drive(0, pause)
        self.assertEqual(self.drive(1.5), 0)  # started over in the same process
        self.assertTrue(self.state()["control"]["paused"])

    def test_a_broken_auto_eco_leaves_the_screens_working(self):
        self.eco = "raise RuntimeError('x')"
        self.assertGreater(self.drive(1.2), 0)
        self.assertEqual(self.state()["cluster_mph"], 45)

    def test_a_picked_speed_beats_the_button_that_engages(self):
        import aicbm_link
        from bluepilot.aicbm.config import DaemonConfig
        from bluepilot.aicbm.follow_gap import DynamicGapController
        from bluepilot.aicbm.scheduler import PressScheduler
        from bluepilot.aicbm.tests.helpers import make_snap
        for picked, button in ((60, "set_dec"), (25, "set_inc")):
            cfg = DaemonConfig()
            sched = PressScheduler(cfg)
            rt = runtime.Runtime(cfg, sched, DynamicGapController(cfg), params_sync=runtime.AicbmParamsSync(cfg, None))
            link = aicbm_link.Link(rt, None, SimpleNamespace(send_button=None), files=self.files)
            link.preset = picked, 1.0
            rt.step(make_snap(now=1.1, v_mph=30, cluster_mph=0, cruise_enabled=False, physical_rx_buttons=(button,)))
            rt.step(make_snap(now=1.12, v_mph=30, cluster_mph=30))
            rt.step(make_snap(now=1.14, v_mph=30, cluster_mph=30))
            self.assertEqual((sched.v_cruise_saved_mph, sched.saved_src), (picked, "control"))

    def test_paths_come_from_the_flags_file(self):
        import aicbm_link
        said = pathlib.Path(server.__file__).read_text()
        for path in (aicbm_link.STATE, aicbm_link.CONTROL):
            self.assertIn(f'default="{path}"', said)

    def test_it_runs_while_parked_only_with_the_link(self):
        on = SimpleNamespace(get_bool=lambda _: True)
        ford = SimpleNamespace(brand="ford", openpilotLongitudinalControl=False)
        for there in (True, False):
            with mock.patch.object(availability.os.path, "exists", return_value=there):
                self.assertEqual(availability.should_run(False, on, ford), there)
                self.assertTrue(availability.should_run(True, on, ford))


if __name__ == "__main__":
    unittest.main()
