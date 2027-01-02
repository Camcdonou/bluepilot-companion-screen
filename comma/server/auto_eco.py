"""Puts the truck in Eco once after it is turned on, the way the driver does: the drive mode button, pressed twice.

A-ICBM calls step() on every pass of its loop (see aicbm_link.py), because only it can use the USB adapter. It is
off unless the file ON_PATH is there, and A-ICBM must be sending (the "enable sunnypilot" switch on, A-ICBM on, not paused).

From recorded drives, on the comma's own wires: the first press opens the mode menu, the second moves it from Normal to
Eco, and the truck changes 2 s later. After a start the truck may ask for 10 s whether to keep the last mode; it takes the
button during that too. Each press is only sent once the truck showed the one before it.

One try per start. If the driver touches the mode, or anything is not as expected, it stops until the next start.
"""
import os

ON_PATH = "/data/companion/auto_eco.on"
OFFROAD_PATH = "/data/params/d/IsOffroad"
MODE_ADDR = 0x420    # what the truck says about its drive mode, on the comma's own wires
SPEED_ADDR = 0x202   # and its speed, which it says long before A-ICBM knows it
BUTTON_ADDR = 0x081  # the steering wheel's other buttons, on the USB adapter's wires
BUTTON_BYTE, BUTTON_BITS, BUTTON_PRESSED = 2, 0x30, 0x10

NORMAL, ECO = 0, 6
MODE_MENU = 1

SETTLE_S = 3.0       # after the truck is turned on
GIVE_UP_S = 30.0     # after the truck is turned on
OFF_S = 5.0          # off for less is the comma restarting itself after a setting changed, not the truck
HOLD_S = 0.1         # how long a press lasts; the driver's take about 0.08 to 0.18
BETWEEN_S = 0.5      # from the menu opening to the second press
SEEN_S = 1.5         # for the truck to show a press
CHANGE_S = 6.0       # for the truck to change after the second
FRESH_S = 3.0        # both messages come once a second


def read_mode(d):
    """(mode, menu, choosing) from 0x420. choosing: 0 no, 1 picked in the menu, 2 changing."""
    return d[3] >> 3, d[2] & 0x0F, d[3] >> 1 & 3


class AutoEco:
    def __init__(self, messaging, on_path=ON_PATH, offroad_path=OFFROAD_PATH):
        self.messaging, self.on_path, self.offroad_path = messaging, on_path, offroad_path
        self.stage = "idle"
        self.note = ""             # how the last start went; A-ICBM's state has it as auto_eco
        self.off_since = None      # None: the truck is on, or not known yet
        self.next_look = -1e9
        self.now = self.started = self.since = 0.0
        self.sock = None
        self.seen_still, self.speed = False, None  # m/s
        self.release = None        # (when, frame) that ends the press on its way
        self._forget()

    def _forget(self):
        self.said, self.said_t, self.speed = None, -1e9, None

    def step(self, now, link, sending, speed=None):
        """sending: A-ICBM may press buttons. speed: what A-ICBM knows, too late to be of use here. Never raises."""
        self.now = now
        try:
            self._release(now, link)
            self._watch_truck(now)
            if self.stage != "idle":
                self._listen(now)
                self._go(now, link, sending)
        except Exception as exc:
            self._stop(f"error {type(exc).__name__}: {exc}")

    def _watch_truck(self, now):
        if now < self.next_look:
            return
        self.next_look = now + 0.5
        try:
            with open(self.offroad_path, "rb") as fp:
                off = fp.read().strip() != b"0"
        except FileNotFoundError:
            off = True
        if off:
            if self.off_since is None:
                self.off_since = now
            if self.stage != "idle":
                self._stop("the truck was turned off")
        elif self.off_since is not None:
            was_off, self.off_since = now - self.off_since, None
            if was_off >= OFF_S and os.path.exists(self.on_path):
                self._forget()
                self.started, self.stage, self.seen_still = now, "wait", False
                self.sock = self.messaging.sub_sock("can", conflate=False)

    def _listen(self, now):
        for msg in self.messaging.drain_sock(self.sock):
            for c in msg.can:
                addr = c.address
                if addr in (MODE_ADDR, SPEED_ADDR) and c.src == 0:
                    d = bytes(c.dat)  # with its signature it is longer than 8
                    if len(d) < 8:
                        continue
                    if addr == MODE_ADDR:
                        self.said, self.said_t = read_mode(d), now
                    else:
                        self.speed = (d[6] << 8 | d[7]) * 0.01 / 3.6

    def _go(self, now, link, sending):
        if now - self.started > GIVE_UP_S:
            return self._stop("the truck was not ready" if sending else "sunnypilot or A-ICBM is off")
        if self.speed is not None and not self.seen_still:
            if self.speed > 1.0:
                return self._stop("already driving")  # the comma came up in the middle of a drive
            self.seen_still = True
        heard_t, button = link.for_screen.get(BUTTON_ADDR, (-1e9, b""))
        if len(button) == 8 and button[BUTTON_BYTE] & BUTTON_BITS:
            return self._stop("the driver pressed the button")
        if self.stage == "wait" and self.said is not None and self.said[1] == MODE_MENU:
            return self._stop("the driver is choosing")
        if not sending:  # A-ICBM takes about 10 s to know the truck again after a start
            return None if self.stage == "wait" else self._stop("A-ICBM stopped sending")
        if self.said is None or now - self.said_t > FRESH_S:
            return self._stop("lost the drive mode") if self.stage != "wait" else None
        mode, menu, choosing = self.said

        if self.stage == "wait":
            if choosing:
                return self._stop("the driver is choosing")
            if now - self.started < SETTLE_S or not self.seen_still:
                return
            if mode != NORMAL:
                return self._stop("already in Eco" if mode == ECO else f"in another mode ({mode})")
            if now - heard_t > FRESH_S or len(button) != 8 or button[0] or button[1]:
                return  # the adapter must hear this button's message before anything is sent
            if not os.path.exists(self.on_path):
                return self._stop("switched off")
            self._press(now, link, button, "opening")
        elif self.stage == "opening":
            if choosing or mode != NORMAL:
                self._stop("the driver is choosing")
            elif menu == MODE_MENU:
                self.stage, self.since = "open", now
            elif now - self.since > SEEN_S:
                self._stop("the truck did not take the first press")
        elif self.stage == "open":
            if choosing or mode != NORMAL or menu != MODE_MENU:
                self._stop("the driver is choosing")
            elif now - self.since >= BETWEEN_S:
                if len(button) != 8 or button[0] or button[1]:
                    return self._stop("another button is pressed")
                self._press(now, link, button, "picking")
        elif self.stage == "picking":
            if mode == ECO:
                self._stop("in Eco")
            elif mode != NORMAL:
                self._stop(f"in another mode ({mode})")
            elif now - self.since > (CHANGE_S if choosing else SEEN_S):
                self._stop("the truck did not take the second press")

    def _press(self, now, link, button, stage):
        idle = bytes(button)
        down = bytearray(idle)
        down[BUTTON_BYTE] |= BUTTON_PRESSED
        self._send(link, bytes(down))
        self.release = (now + HOLD_S, idle)
        self.stage, self.since = stage, now
        print(f"[AUTO-ECO] pressed the drive mode button ({stage})", flush=True)

    def _release(self, now, link):
        if self.release is not None and now >= self.release[0]:
            idle, self.release = self.release[1], None
            self._send(link, idle)

    @staticmethod
    def _send(link, data):
        line = f"t{BUTTON_ADDR:03X}8{data.hex().upper()}\r".encode()
        if link.fd is None or os.write(link.fd, line) != len(line):
            raise OSError("the USB adapter did not take it")

    def _stop(self, why):
        if self.stage != "idle":
            print(f"[AUTO-ECO] {why}", flush=True)
            self.note = f"{why}, {self.now - self.started:.0f} s after the start"
        self.stage, self.sock = "idle", None
