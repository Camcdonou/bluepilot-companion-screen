"""auto_eco.py against a pretend truck that does what the recorded drives show."""
import os
import pathlib
import sys
import tempfile
import types
import unittest
import warnings

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "server"))
from auto_eco import AutoEco

warnings.simplefilter("ignore", ResourceWarning)
IDLE = bytes.fromhex("0000000500000000")


class Truck:
    """Its clock runs in steps of 20 ms, like A-ICBM's loop."""

    def __init__(self, mode=0, popup=10.0, hears=True, takes=True, off_s=60.0, on=True):
        self.dir = tempfile.TemporaryDirectory()
        self.offroad, self.switch = os.path.join(self.dir.name, "off"), os.path.join(self.dir.name, "on")
        self.set_offroad(True)
        if on:
            open(self.switch, "w").close()
        self.mode, self.popup, self.hears, self.takes = mode, popup, hears, takes
        self.t, self.start, self.sent, self.queue = 1000.0, None, [], []
        self.menu_until = self.picked = None
        self.speed, self.sending, self.down = 0.0, True, False
        self.rd, self.wr = os.pipe()
        os.set_blocking(self.rd, False)
        self.link = types.SimpleNamespace(fd=self.wr, for_screen={})
        self.eco = AutoEco(types.SimpleNamespace(sub_sock=lambda *a, **k: object(), drain_sock=lambda s: self.drain()),
                           self.switch, self.offroad)
        self.run(off_s)
        self.turn_on()

    def set_offroad(self, off):
        with open(self.offroad, "w") as fp:
            fp.write("1" if off else "0")

    def turn_on(self):
        self.set_offroad(False)
        self.start = self.t

    def drain(self):
        out, self.queue = self.queue, []
        return out

    def press(self):
        """The mode button, whoever pressed it."""
        if self.menu_until is None or self.t > self.menu_until:
            self.menu_until = self.t + 4.0
        elif self.picked is None:
            self.picked = (self.t, {0: 6, 6: 1, 1: 0}[self.mode])

    def say(self):
        menu, choosing = 0, 0
        if self.menu_until is not None and self.t < self.menu_until:
            menu = 1  # also over the start menu
        elif self.t - self.start < self.popup:
            menu = 7
        shown = self.mode
        if self.picked is not None:
            menu, choosing = 1, 1
            if self.t - self.picked[0] > 2.0:
                self.mode, self.picked, self.menu_until = self.picked[1], None, None
                shown, menu, choosing = self.mode, 0, 0
        return bytes([0xFE, 0x1F, menu, shown << 3 | choosing << 1 | 1, 0x0B, 0xF0, 0, 0]) + bytes(8)  # and a signature

    def run(self, seconds, speed=None):
        for _ in range(round(seconds / 0.02)):
            self.t += 0.02
            tick = round(self.t / 0.02)
            if self.start is not None:
                if tick % 10 == 0:
                    frame = types.SimpleNamespace(address=0x420, src=0, dat=self.say())
                    kph = round(self.speed * 360)
                    speed = types.SimpleNamespace(address=0x202, src=0, dat=bytes([0, 0, 0, 0, 0, 0, kph >> 8, kph & 255]))
                    self.queue.append(types.SimpleNamespace(can=[types.SimpleNamespace(address=0x82, src=0, dat=b""), speed, frame]))
                if self.hears and tick % 50 == 0:
                    self.link.for_screen[0x081] = (self.t, IDLE)
            self.eco.step(self.t, self.link, self.sending)
            try:
                data = os.read(self.rd, 100)
            except BlockingIOError:
                continue
            for line in data.split(b"\r")[:-1]:
                assert line[:5] == b"t0818", line
                frame = bytes.fromhex(line[5:].decode())
                self.sent.append((round(self.t - self.start, 2), frame))
                if frame != IDLE and self.takes:
                    self.press()

    def presses(self):
        return [t for t, f in self.sent if f != IDLE]


class AutoEcoTest(unittest.TestCase):
    def test_two_presses_3_s_after_the_start(self):
        k = Truck()
        k.run(60)
        self.assertEqual(k.mode, 6)
        first, second = k.presses()
        self.assertGreaterEqual(first, 3.0)  # the start menu is still up
        self.assertLess(second, 5.0)
        down = bytes.fromhex("0000100500000000")  # as the button itself says it
        self.assertEqual([f for _, f in k.sent], [down, IDLE, down, IDLE])
        self.assertAlmostEqual(k.sent[1][0] - k.sent[0][0], 0.1, delta=0.03)

    def test_with_or_without_the_start_menu(self):
        for popup in (0.0, 3.2, 1e9):
            with self.subTest(popup):
                k = Truck(popup=popup)
                k.run(10)
                self.assertEqual((k.mode, len(k.presses())), (6, 2))

    def test_switched_off_before_the_first_press(self):
        k = Truck()
        k.run(1.0)
        os.remove(k.switch)
        k.run(60)
        self.assertEqual(k.sent, [])

    def test_it_does_not_fight_the_driver_later(self):
        k = Truck()
        k.run(30)
        k.mode = 0
        k.run(600)
        self.assertEqual((k.mode, len(k.presses())), (0, 2))

    def test_the_driver_chooses_first(self):
        k = Truck()
        k.run(1.5)
        k.press()
        k.run(0.5)
        k.press()
        k.run(60)
        self.assertEqual((k.mode, k.presses()), (6, []))

    def test_the_driver_presses_between_the_two(self):
        k = Truck()
        while not k.presses():
            k.run(0.02)
        k.run(0.3)
        k.press()
        k.run(60)
        self.assertEqual((k.mode, len(k.presses())), (6, 1))  # Eco by the driver's own press, and not one too many

    def test_the_drivers_press_is_heard_on_the_adapter(self):
        k = Truck()
        k.run(2.0)
        k.link.for_screen[0x081] = (k.t, bytes.fromhex("0000100500000000"))
        k.run(0.02)
        k.run(60)
        self.assertEqual(k.presses(), [])

    def test_nothing_is_sent(self):
        for name, changed in {"already Eco": dict(mode=6), "another mode": dict(mode=1), "button not heard": dict(hears=False),
                              "switched off": dict(on=False)}.items():
            with self.subTest(name):
                k = Truck(**changed)
                k.run(120)
                self.assertEqual(k.sent, [])
                self.assertEqual(k.eco.stage, "idle")

    def test_sunnypilot_off(self):
        k = Truck()
        k.sending = False
        k.run(31)
        k.sending = True  # turned on later: not in the middle of a drive
        k.run(60)
        self.assertEqual(k.sent, [])
        self.assertIn("is off", k.eco.note)

    def test_aicbm_knows_the_truck_only_after_10_s(self):
        k = Truck()
        k.sending = False
        k.run(11)
        self.assertEqual(k.sent, [])
        k.sending = True
        k.speed = 5.0  # it stood still first
        k.run(20)
        self.assertEqual(k.mode, 6)
        self.assertLess(k.presses()[1], 13.0)
        self.assertRegex(k.eco.note, "^in Eco, 1[345] s after")

    def test_the_driver_is_heard_during_that_wait(self):
        for what in ("menu", "button"):
            k = Truck()
            k.sending = False
            k.run(5)
            if what == "menu":
                k.press()
            else:
                k.link.for_screen[0x081] = (k.t, bytes.fromhex("0000100500000000"))
            k.run(6.5)
            k.sending = True
            k.run(40)
            self.assertEqual(k.sent, [], what)

    def test_the_comma_comes_up_while_driving(self):
        k = Truck()
        k.run(0.02)
        k.eco.speed, k.eco.seen_still, k.speed = None, False, 20.0
        k.run(20)
        k.speed = 0.0
        k.run(60)
        self.assertEqual(k.sent, [])

    def test_driving_off_right_after_the_start(self):
        k = Truck()
        k.run(3.0)
        k.speed = 5.0
        k.run(60)
        self.assertEqual(k.mode, 6)

    def test_the_comma_restarting_itself_is_not_a_start(self):
        k = Truck()
        k.run(30)
        k.mode = 0
        k.set_offroad(True)
        k.run(2)
        k.set_offroad(False)
        k.run(60)
        self.assertEqual(len(k.presses()), 2)

    def test_once_for_every_start(self):
        k = Truck()
        k.run(30)
        k.set_offroad(True)
        k.run(60)
        k.mode = 0
        k.turn_on()
        k.run(30)
        self.assertEqual((k.mode, len(k.presses())), (6, 4))

    def test_a_press_the_truck_ignores_is_not_repeated(self):
        k = Truck(takes=False)
        k.run(120)
        self.assertEqual((k.mode, len(k.presses()), k.sent[-1][1]), (0, 1, IDLE))

    def test_turned_off_in_the_middle_lets_go_of_the_button(self):
        k = Truck()
        while not k.presses():
            k.run(0.02)
        k.set_offroad(True)
        k.run(30)
        self.assertEqual([f == IDLE for _, f in k.sent], [False, True])

    def test_a_dead_adapter_does_not_stop_aicbm(self):
        k = Truck()
        os.close(k.rd)
        k.rd = os.open(os.devnull, os.O_RDONLY)
        k.run(60)
        self.assertEqual((k.eco.stage, k.mode), ("idle", 0))


if __name__ == "__main__":
    unittest.main()
