# BluePilot companion screen

Tiny Tina, a touch strip for a truck with a comma that runs BluePilot 8 and A-ICBM. A hobby project of its own: not made
or checked by BluePilot, comma or Ford. The comma's side of it (`companion_server.py`) isn't in here; without it there is the demo.

It is a tiny Linux made for one job: get a picture on the screen as soon as the truck
turns on. It is built with [Buildroot](https://buildroot.org) 2026.11 and holds
only the screen, touch, Wi-Fi, SSH and Tiny Tina.

It runs a Waveshare 11.9" touch strip (320 x 1480). Power to picture takes about
10 seconds; the Pi itself uses 4 of them before anything of ours starts.

The app starts at power-on and finds the comma by itself. It shows what the
comma says, and with the comma's PIN (menu, Setup, Control PIN) its keys change
A-ICBM's speed, AUTO and pause, and the menu changes the comma's own settings.

## What is on the card

| Part | What it is |
|---|---|
| 1 `TINA` | Start-up files and `wifi.txt`, readable on a Mac |
| 2 and 3 | Two copies of the system, a and b. Read-only, so losing power can't hurt them |
| 4 `data` | The only part it writes to: SSH's identity, the Wi-Fi names and, later, settings |

Who may log in over SSH, the Wi-Fi and the PIN are only ever in `data`: every card gets the same system.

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
| `settings` | Tina's own settings, Debug, and the file they are kept in, with the favorites; one the comma no longer has turns gray |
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
says what is missing. The demo is a switch under Setup, is off by default, and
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
A-ICBM's own `control.dashcam` says which it is; until it has, and from one that doesn't say, it's the normal screens.

In reverse the truck from above takes over (`reverse`): the wheels' path, the
truck's own four rear sensors, and its cross-traffic alert. Ford gives the sensors'
steps no distance, so neither does Tina. The comma joins Tina's hotspot while still in
Park, so that this is there for backing out.

`python3 stand_in.py` plays the comma for 48 seconds, for trying it without a
truck: `LIVE=1 COMMA=127.0.0.1 shot <folder> 10 10 10` draws pictures of it. `--off` has sunnypilot off.

## Building

Needs [Lima](https://lima-vm.io) on the Mac, with a Linux named `tina-builder`
that has Buildroot in its home folder.

1. `./build.sh` puts the card image and the update in `out/`. `VERSION` says which version it is.
2. `./test.sh`, inside the Linux, tries the update and Wi-Fi scripts on pretend
   cards, and the Update button on a pretend GitHub (`test_github.py`).

## Wi-Fi

| Mode | What it does |
|---|---|
| Hotspot | Its own 5 GHz network, the one the comma already knows from the older screens. Tina always starts in it |
| Home | Joins the home Wi-Fi, for updates. Out of its reach for about a minute, it goes back to Hotspot |

The mode is picked under Setup in the settings, or with `tina-wifi hotspot` or
`tina-wifi home`. The names and passwords are only on Tina's card, in
`/data/wifi/hotspot` and `/data/wifi/home1`, `home2` and so on:

```
name=
password=
```

`wifi.txt` in the start-up files, which a Mac can open, adds one more home network.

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

`main` holds the latest Stable version, and new work goes on `dev`. Raise `VERSION`, commit, push, and then:

    ./release.sh dev "What's new, in a few words"
    ./release.sh stable 0.2.0

The first builds it, tests it, signs it and puts it on GitHub for screens set to Dev. The second, after some drives,
gives the very same file to everyone and moves `main` up to that version. The signing key is only on the Mac, in
`~/.config/bluepilot-companion-screen`: keep a copy somewhere safe, because without it no screen takes another update.

### Straight from the Mac

`./build.sh && ./update.sh` sends a new system over the home Wi-Fi, without GitHub. If Tina comes back
with a picture, `update.sh` keeps it.

## Licenses

Our own code is under the MIT license. The blind spot sign is from openpilot (`app/art/LICENSE-openpilot.txt`), the font is
Roboto (`app/fonts/LICENSE.txt`), `stb_truetype.h` says its own at the end, and map files are © OpenStreetMap contributors,
ODbL. The system is made of many open source programs under their own licenses; their sources are among the releases.
