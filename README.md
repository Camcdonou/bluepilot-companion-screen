# BluePilot Companion Screen

An open-source, fast-booting Raspberry Pi 4 + Waveshare 11.9" (320 × 1480) touch strip companion display for comma devices running **BluePilot 8**. A hobby project of its own: not made or checked by BluePilot, comma, or Ford.

It is a tiny read-only Linux image built with [Buildroot](https://buildroot.org) 2026.11 designed to do one job: put a crisp 58 FPS companion display on screen as soon as your vehicle powers on (~10 s power-to-picture, including the BluePilot boot animation).

## Two ways to connect over Bluetooth (Wi-Fi stays free!)

| Mode | Comma setup | What works |
|---|---|---|
| **Tier 1 — Native BluePilot 8 Bluetooth LE** *(default)* | **Zero install** — just open BluePilot *Settings → Companion → Pair* and enter the 6-digit code on the Pi | 10 Hz live driving HUD (speed, cruise, path/lanes, lead car, hybrid battery), full parked & driving comma settings, drive bookmarking. Both comma and Pi stay on normal Wi-Fi. |
| **Tier 2 — With our script on the comma** | **1-line install** (`comma/install.sh`) | Everything in Tier 1 **plus** A-ICBM live and its controls, the truck's gauges, GPS for the Pi's offline map, speed limits, and blind-spot, steering and reverse cues. |

### Pairing over Native BluePilot 8 Bluetooth (Tier 1)
1. On your comma (BluePilot 8): open **Settings → Companion**, turn **Bluetooth** and **Live view while driving** ON, then tap **Pair** to display `BP-XXXX` and a 6-digit code.
2. On the Pi screen: open **Menu → Setup → Connection → Pair your comma**, wait for the scan, tap **`BP-XXXX`**, and enter the 6-digit code.
3. Done! Bluetooth handles the comma link while Wi-Fi stays in station (Home) mode for OTA updates and SSH.

### Everything else, with one script (Tier 2)
On a comma with a fresh BluePilot 8, over SSH and with the truck off, once BluePilot has finished building and has started:

```sh
curl -fsSL https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev/comma/install.sh | bash
```

It checks the comma first, then asks what it needs to know, and sets up:

| What | Where |
|---|---|
| The Bluetooth link to the screen, a service | `/data/companion-bt` |
| Our server (A-ICBM, the truck's gauges, map, settings), a service only the comma itself can reach | `/data/companion` |
| A control PIN for the screen's buttons: you choose it, or keep the one you had | `/data/companion/control.pin` |
| The A-ICBM hook, **only if you say yes**: a few lines in two of BluePilot's own files | `bluepilot/aicbm/` |

Then type the PIN on the screen (menu, Setup, Connection), pair it if it isn't yet, and restart the comma once for the hook.

**After a BluePilot update**, run it again: an update takes the hook out, and the script offers to put it back. Everything else stays. `--check` only looks and changes nothing. The gauges and A-ICBM are made for and tried on a 2025 Ford Maverick; what another truck doesn't say stays a dash. For road names, download a map in the comma's own settings.

**What comes from where.** The drive itself (speed, lanes, lead, speed limits, blind spots, steering) is read by BluePilot's own code, the same that feeds its phone app. Our server only adds what BluePilot doesn't have: A-ICBM, the truck's gauges, and the position for the map.

**Locked with the pairing.** The add-on's link is encrypted with a key made from the screen's BluePilot pairing. Until the first screen that can do this connects, older screens still get in; after that, only paired ones do. Forgetting the screen on the comma shuts it out of the add-on too, at its next connection. To let an older screen version in again, delete `/data/companion-bt/locked` on the comma, and pair the screen again if it says the comma won't lock the link.

To remove all of it, the hook too (your PIN and favorites stay, unless you add `--purge`):

```sh
curl -fsSL https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev/comma/install.sh | bash -s -- --uninstall
```

**Headless / AI-agent flags** (non-interactive, machine-readable `--json`, exit code `0` ok / `3` incompatible):

```sh
./comma/install.sh --headless --check --json      # inspect installed version & compatibility
./comma/install.sh --headless --install --json    # verify compatibility, install/upgrade idempotently
./comma/install.sh --headless --install --aicbm-hook --json  # the hook too: without this flag it is left out
./comma/install.sh --headless --install --dry-run --json
./comma/install.sh --headless --uninstall --json  # clean removal
```

## What is on the card

| Part | What it is |
|---|---|
| 1 `TINA` | Start-up files and `wifi.txt`, readable on a Mac or PC |
| 2 and 3 | Two copies of the system, `a` and `b`. Read-only SquashFS, so power cuts never corrupt the card |
| 4 `data` | Persistent storage: settings, device name, Bluetooth bond, Wi-Fi credentials, SSH keys, offline map |

No personal Wi-Fi passwords, hotspot credentials, PINs, or SSH keys are ever baked into the system image — everything is configured on-device through **Setup** or in `data`.

## Quick start (flashing a release)

To run BluePilot Companion Screen on a Raspberry Pi 4 and Waveshare 11.9" touch strip without building from source:

- [ ] **1. Download `new-card.img.gz`** from [GitHub Releases](https://github.com/Camcdonou/bluepilot-companion-screen/releases).
- [ ] **2. Flash it to a microSD card** using Raspberry Pi Imager (*Use custom*) or Balena Etcher (no need to unzip first).
- [ ] **3. Optional boot-partition setup** (re-insert the card so `TINA` mounts on your computer):
  - Open `wifi.txt` to pre-fill your home Wi-Fi (`name=` and `password=`), or configure Wi-Fi directly on the touch screen.
  - Copy your SSH public key (e.g. `~/.ssh/id_ed25519.pub`) onto `TINA` as `ssh.pub` *(optional, for SSH)*.
  - Eject safely.
- [ ] **4. Boot and set up on-screen** (~10 s to picture):
  - **Setup → Wi-Fi:** Scan & join home Wi-Fi for OTA updates and SSH (disconnect, change password, or forget networks anytime).
  - **Setup → Connection:** Scan and pair with your BluePilot 8 comma using the 6-digit code, and enter its control PIN.
  - **Setup → This screen:** Set its name (updates `.local` hostname live), gas tank size (or EV), startup animation and direction, and restart it.
  - **Setup → Status:** Whether everything works and what to check if not, with the flags, history, button presses and technical numbers behind it.
  - **Setup → Updates:** Switch between **Stable** and **Dev** channels with size, live download speed, and confirmation before installing.
  - **Setup → This screen → Demo drive:** Try every screen without a comma connected.
- [ ] **5. Optional setup over SSH** (`ssh root@bluepilot.local`):
  - **Backlight dimmer:** calibrate GPIO18 with `tina-lamp try 40` and `tina-lamp keep <dimmest> <brightest>`.
  - **Offline map:** pack a state extract with `map/pack.cpp` and copy it to `/data/tina/map`.
  - **Pi EEPROM:** hide boot text and save ~1 s (see [The Pi's startup chip](#the-pis-startup-chip)).

## The app

It is in `app/`, in C++, and draws every picture itself, about 58 a second. The
driving keys are always on the left. On the right are the settings, or the views, in
three groups. Sideways goes to the next group and always lands on its first view; up
and down goes through the views of one:

| Road | Truck | Parked |
|---|---|---|
| the road | tires, heat, gas, mpg | before you go |
| what the model sees | where the power goes | this drive |
| what happened, and why | G-force, steering, all-wheel drive | |

What happened is a list that scrolls under the finger, the newest on top. Parked starts
with this drive once there was one. What it should look like is in `design/`.

| File | What |
|---|---|
| `link`, `json` | Finds the comma by its beacon and asks it for `/state`, ten times a second |
| `menu`, `comma` | The comma's own settings, for Favorites, A-ICBM and Comma. The list is the file sunnylink's pages are made from, asked for when the comma shows up, so no setting is named here; these show it and send one change at a time |
| `orders` | What the keys ask of A-ICBM: sent once with the comma's PIN, and shown until A-ICBM says yes or no |
| `drive`, `live` | What is going on: from the comma (`live`), or from the demo (`drive`) |
| `lanes` | How many lanes there are and which is yours: the best guess from the camera and the map |
| `road` | The live road, with those lanes |
| `map`, `area` | The map view: the road from above with the line you follow, the car ahead, curves and the next speed limit; and the reader of the map on the card |
| `panel` | The keys, the numbers, swiping and pressing |
| `views`, `history` | The other views, and what they remember of the drive |
| `simple` | The whole strip while sunnypilot is off |
| `updates` | The Updates screen under Setup |
| `tank` | Miles and gas since the last fill-up, for the average mpg |
| `settings` | Tina's own settings, and the file they are kept in, with the favorites; one the comma no longer has turns gray |
| `setup` | Setup's five cards and what they open: Connection, Wi-Fi, This screen |
| `status` | Status: whether it all works, how far the truck's data gets, and the technical numbers of this screen and of the comma |
| `flags` | The Flag key, what it keeps, and the page under Status to look at it |
| `waking` | The startup screen, once after every power-on. A touch skips it |
| `canvas`, `screen` | Drawing; the strip and the touch layer |
| `lamp` | Dims the lamp behind the strip |
| `bake.py` | Packs the art into `assets.bin`, which git ignores |
| `shot` | Taps and swipes without a screen, and saves pictures |

`./app-run.sh` builds the app and shows it on the screen right away. A restart goes back
to the installed one. If the app can't stay up three times in a row, a plain
screen with the two Wi-Fi keys takes over.

Brightness dims the lamp behind the strip, through a resistor from pin 12 (GPIO18)
to the pad [Waveshare shows](https://www.waveshare.com/wiki/11.9inch_HDMI_LCD#FAQ).
How much signal is dim or bright depends on the resistor, and it can work backwards,
so find both ends by eye once: `tina-lamp try 40` over SSH, then
`tina-lamp keep <dimmest> <brightest>`. Until then it only darkens the picture.
On Auto it follows the truck's own light sensor, six steps from 30% at night
through 55% at dusk to 120% by day (in `Settings::bright`). Always day and Always night hold the ends of that,
and plus or minus makes it manual. The slider shows where it is now. 0% is the
least that can still be read. The lamp ends at 100%; 110 and 120% lift the darker
colours of the picture instead.

What isn't known is shown as a dash, never as a number. If the comma goes quiet
for 2.5 seconds every number turns into one, and after 20 more the garage page
says what is missing. The demo is a switch under Setup, This screen, is off by default, and
says DEMO on every page with numbers.

Tires, the hybrid battery and engine heat only pass by A-ICBM's USB adapter. They are
dashes until A-ICBM passes them on.

The truck can also go to Eco by itself, once after every start: with `auto_eco.py` on the comma, and then
Settings, A-ICBM, Drive mode turns it on. It needs "enable sunnypilot" on, starts 3 seconds after the truck, and leaves the
mode alone after that.

Worked out by Tina, so shown with a ~: the average mpg, from the gas gauge, the odometer
and Ford's 13.8 gallons, once 8% of a tank is gone; and what slowing won back, measured at
the wheels. A tire is called low when it is 5 psi under the other three, as Ford's own
number for them isn't sent. A message on the road stays 6 seconds at least; a tap on it
opens the list, and a tap on a warning hides it until the next time.

The four amounts over the limit are presets: the one you pick stays picked when the limit
changes, and what it adds goes along (the third is +2 below 35, +3 below 55 and +5 from
there up). An amount you set with − and + that isn't one of the four stays as it is.

Tap one of the four, or slide the green bubble to it. Nothing is asked of A-ICBM until the finger lets go, and then only
once. If A-ICBM is paused, the comma goes away or AUTO changes before that, nothing is. An amount in between shows as a
small mark under the four.

With AUTO off the bar is a strip of speeds, every 5 mph from 15 to 85. In the middle, a shade lighter, is the one closest to
how fast you drive. A swipe only looks at slower or faster ones; a tap sets one, and a white bubble shows which. Six
seconds after the last touch it goes back to your speed, but never under a finger.

Green is A-ICBM's colour, and means that all is well; white is your own speed; teal is Eco, electric and the hybrid battery;
amber is slowing down or a warning; red is paused or stop.

The street, the next speed limit and early curve warnings come from the road maps
the comma has downloaded (`companion_map.py`, on the comma). Where the map or the camera
isn't sure how wide the road is, it draws the best guess; numbers are never guessed.

A swipe up on the road shows the map. Its roads, houses, parks and water are in one file for the whole
state on Tina's card, `/data/tina/map`; nothing is looked up online. The comma only says where the truck is
and which way its road goes on (`here` and `way` in the `map` part of `/state`). Without them the view says so and
draws only what the camera sees. `map/pack.cpp` makes the file from a state of
[Geofabrik's OpenStreetMap extracts](https://download.geofabrik.de) (© OpenStreetMap contributors, ODbL); then, on the same Wi-Fi:

    scp out/map root@tiny-tina.local:/data/tina/map.new && ssh root@tiny-tina.local 'mv /data/tina/map.new /data/tina/map && killall tina'

Its colours are a setting of their own under Screen, Map: Auto goes along with the road view, Dark and Light stay.

With "enable sunnypilot" off on the comma, a simple screen takes the place of everything: speed and
limit, the time, temperatures and gas, with the cats on the clock. It has no keys for A-ICBM, and its
brightness is always on Auto, whatever was set. Low tires and open doors are still told, with an OK
button. More brings the normal screens until the truck is turned off, with a Simple key to go back.
Reverse looks as it always does, with the time in place of the keys. Below about 12 mph, when the rear sensors see
someone close behind, they take the place of the clock until nobody is there (`Behind::drawPlain`).
A-ICBM's own `control.dashcam` says which it is; until it has, and from one that doesn't say, it's the normal screens.

BluePilot's own alerts show too (`alerts`), and as there is no speaker, the more serious ones take more room. Small ones
are a message on the road: a turn that is too tight, leaving your lane, a car in your blind spot. Only when you aren't watching
or it is about to let go, "Pay Attention" and the like fill everything beside the keys in amber, and DISENGAGE does in red,
with the speed still there. TAKE CONTROL and BRAKE! flash over the whole strip, keys too, two times a second and never
faster. A lost link takes them away at once. Arrows show a lane change; when someone is in that lane, that side turns red.
All this needs the comma add-on 0.8.0. Don't count on it: the comma's own screen and sounds come first.

Flag is for when A-ICBM does something odd. It's off by default; the switch is on its page, under Setup, Status, Flags, and it
takes the place of Pause. One tap keeps the 30 seconds before it and the 30 after it: speed, target, what the model wanted and
what it slowed for, with the speed limit, the car ahead and the road you were on. That stays on Tina's own card, in
`/data/tina/flags`, the last 50, until you delete it. Tina doesn't know the date on the road, so it says which drive it was. The
same tap asks BluePilot for a bookmark in the comma's recording, as its phone app does; the message says so if that didn't work.
If A-ICBM is paused some other way, the key turns into PAUSED, to start it again.

Details, under Status, also has a page for the comma itself: how busy, full and hot it is, by its own word (BluePilot's `deviceState`).
It's read once a second while that page is open, and every ten seconds otherwise, for the graphs and for a warning on the road:
"Comma is getting hot" from 6 degrees below where BluePilot stops driving (100°C on a comma 4, 96 on the others). Both this and the
bookmark by way of the add-on need the add-on 0.9.0. Speeds from 15 to 19 mph need 0.10.0.

In reverse the truck from above takes over (`reverse`): the wheels' path, the
truck's own four rear sensors, and its cross-traffic alert. Ford gives the sensors'
steps no distance, so neither does Tina. The comma joins Tina's hotspot while still in
Park, so that this is there for backing out.

Below about 12 mph the truck's rear sensors work in Drive too, and then Tina shows who is close behind (`Behind` in `reverse`):
the truck moves up the road a little, bands behind it come closer on the side where something is, and the top right corner has
the small reverse picture with all four sensors. Yellow, amber and red are the same steps as in reverse. It's hidden in Park.
A warning or "Green light" takes the corner from it; the other messages wait. The sensors can't tell a car from a wall.

`python3 stand_in.py` plays the comma for 48 seconds, for trying it without a
truck: `LIVE=1 COMMA=127.0.0.1 shot <folder> 10 10 10` draws pictures of it. `--off` has sunnypilot off. `--alerts` shows
BluePilot's alerts one after another. `--behind` has someone stop close behind.

## Building

Buildroot itself and build outputs (`out/`, `app/assets.bin`) are intentionally gitignored. Building from source produces `out/tiny-tina.img.gz` (compressed SD card image) and `out/tiny-tina-update.tar` (OTA bundle).

### Option A: macOS (using Lima)

- [ ] **1. Install host tools**
  ```bash
  brew install lima openssl gh
  python3 -m pip install pillow
  ```
- [ ] **2. Create the `tina-builder` Linux VM**
  ```bash
  limactl start --name=tina-builder --cpus=8 --memory=8 --disk=40 template://ubuntu
  ```
- [ ] **3. Install Buildroot prerequisites and Buildroot 2026.11 inside `tina-builder`**
  ```bash
  limactl shell tina-builder sh -c '
    sudo apt-get update && sudo apt-get install -y \
      sed make binutils build-essential diffutils gcc g++ bash patch gzip bzip2 \
      perl tar cpio unzip rsync file bc findutils git wget curl openssl libssl-dev \
      python3 busybox
    cd "$HOME"
    wget https://buildroot.org/downloads/buildroot-2026.11.tar.xz
    tar xf buildroot-2026.11.tar.xz
  '
  ```
- [ ] **4. Bake assets, build, and test**
  ```bash
  python3 app/bake.py     # builds app/assets.bin (also run automatically by build.sh)
  ./build.sh              # puts tiny-tina.img.gz and tiny-tina-update.tar in out/ (first build takes ~20–40 min)
  limactl shell --workdir=/ tina-builder sh -c '$HOME/tina-pi/test.sh'
  ```

### Option B: Native Linux

- [ ] **1. Install the same `apt-get` packages above** (plus `python3-pil`) and extract `buildroot-2026.11.tar.xz` into `~/buildroot-2026.11`.
- [ ] **2. Bake assets, build, and test**
  ```bash
  python3 app/bake.py
  make -C ~/buildroot-2026.11 BR2_EXTERNAL="$PWD" O=~/out tina_pi4_defconfig
  make -C ~/out -j"$(nproc)"
  ./test.sh
  ```
  Outputs land in `~/out/images/tiny-tina.img` and `~/out/images/tiny-tina-update.tar`.

`VERSION` sets the version baked into the build. `./test.sh` tests the update and Wi-Fi scripts on pretend cards and exercises the Update flow against a pretend GitHub (`test_github.py`).

## Wi-Fi

Wi-Fi runs in station (Home) mode for OTA updates, NTP time sync, and SSH; the comma connects exclusively over Bluetooth (Hotspot mode is disabled).

Manage networks under **Setup → Wi-Fi**, or via `tina-wifi home`, `tina-wifi disconnect`, `tina-wifi forget [ssid]`, and `tina-wifi scan`. Saved network credentials live only on the Pi's `data` partition in `/data/wifi/home1` as:

```
name=
password=
```

`wifi.txt` on the boot partition (`TINA`) can pre-seed a home network on first boot until managed on-screen.

## Getting in

Put your public SSH key on the card's `TINA` part as `ssh.pub`, beside `wifi.txt`. Then
`ssh root@tiny-tina.local`, with the key only; there is no password. Without that file nobody can log in. Tina has to be
in Home mode or on a network cable.

## The Pi's startup chip

It used to show its own text before anything of ours could. These settings hide
that, and save a second. They are on the chip, not on the card, so a new Pi needs
them again (`rpi-eeprom-config`, from Raspberry Pi):

```
DISABLE_HDMI=1
NET_INSTALL_ENABLED=0
NET_INSTALL_AT_POWER_ON=0
```

With the screen off that early, a Pi that finds no card stays black. The green
light on the board still blinks its error.

## Updating

Setup, Updates. Tina looks for a new version once after every start on the home Wi-Fi, and installs one only
when asked to, with the truck standing still. Stable versions were tried on drives first; Dev has the newest.

It goes onto the copy of the system that isn't running and is started once as a trial. When the
picture and the Wi-Fi have worked for a minute it stays. If not, or if the power goes before that, the old one is
back. Settings, Wi-Fi, PIN and map are not part of the system and stay as they are.

Tina only takes what was signed with the key that belongs to `board/update.pub`, so nobody who gets into the
GitHub account can put something on the screen. A copy of this project that makes its own versions needs its own
key there, and its own address in `tina-update`.

### Putting a version out

`main` holds the latest Stable version, and new work goes on `dev`.

- [ ] **1. One-time signing key setup** *(already done for this repo; required if you fork)*
  ```bash
  mkdir -p ~/.config/bluepilot-companion-screen
  openssl genpkey -algorithm ed25519 -out ~/.config/bluepilot-companion-screen/signing.key
  chmod 600 ~/.config/bluepilot-companion-screen/signing.key
  openssl pkey -in ~/.config/bluepilot-companion-screen/signing.key -pubout -out board/update.pub
  ```
  Keep an offline backup of `signing.key` (never commit it) — without it no screen takes another update. If you fork, also update `repo=` in `board/overlay/usr/sbin/tina-update`.
- [ ] **2. Authenticate GitHub CLI**: `gh auth login`
- [ ] **3. Cut a Dev release**: raise `VERSION` on `dev`, commit, `git push origin dev`, then run:
  ```bash
  ./release.sh dev "What's new, in a few words"
  ```
  This builds, tests, signs `update.signed` (`channel=dev`), uploads Buildroot `legal-info` open-source tarballs when dependencies change, creates prerelease `v<version>` with `update.tar` and `new-card.img.gz`, and updates `dev-latest`.
- [ ] **4. Promote to Stable** (after testing on drives):
  ```bash
  ./release.sh stable 0.2.0
  ```
  This re-signs the exact Dev `update.tar` for `channel=stable`, marks `v0.2.0` as the latest GitHub Release, and fast-forwards `main` to `v0.2.0`.

### Straight from the Mac

`./build.sh && ./update.sh` sends a new system over the home Wi-Fi, without GitHub. If Tina comes back
with a picture, `update.sh` keeps it.

## Licenses

Our own code is under the MIT license. The blind spot sign is from openpilot (`app/art/LICENSE-openpilot.txt`), the font is
Roboto (`app/fonts/LICENSE.txt`), `stb_truetype.h` says its own at the end, and map files are © OpenStreetMap contributors,
ODbL. The system is made of many open source programs under their own licenses; their sources are among the releases.
