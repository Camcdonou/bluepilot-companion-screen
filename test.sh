#!/bin/sh
# Tries the update and Wi-Fi scripts on pretend cards. Runs on Linux with
# BusyBox, the same tools the Pi has: ./test.sh
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
bin=$t/bin; mkdir "$bin"
for a in $(busybox --list); do ln -s "$(command -v busybox)" "$bin/$a"; done
command -v wpa_passphrase >/dev/null || {
	printf '#!/bin/sh\n[ ${#2} -ge 8 ] || exit 1\nprintf "network={\\n\\tssid=\\"%%s\\"\\n\\t#psk=\\"%%s\\"\\n\\tpsk=abc123\\n}\\n" "$1" "$2"\n' > "$bin/wpa_passphrase"; chmod +x "$bin/wpa_passphrase"; }
ran=0 bad=0
ok() { ran=$((ran + 1)); if ! eval "$2"; then bad=$((bad + 1)); echo "FAILED: $1"; fi; }
up() { PATH=$bin BOOT=$t/boot CARD=$t/part CMDLINE=$t/cmdline WORK=$t/work WIFI=$t/wifi STATUS=$t/status busybox sh "$here/board/overlay/usr/sbin/tina-update" "$@"; }

fresh() {
	rm -rf "$t/boot" "$t/slot"; mkdir -p "$t/boot/a" "$t/boot/b" "$t/slot/overlays"
	cp "$here/board/config.txt" "$t/boot/"
	echo old > "$t/boot/a/kernel8.img"; echo old > "$t/boot/b/kernel8.img"
	head -c 3000000 /dev/zero > "$t/part2"; head -c 3000000 /dev/zero > "$t/part3"
	echo "root=/dev/mmcblk0p2 ro" > "$t/cmdline"
	head -c 1234567 /dev/urandom > "$t/slot/rootfs.squashfs"
	echo new > "$t/slot/kernel8.img"; echo dtb > "$t/slot/bcm2711-rpi-4-b.dtb"; echo r > "$t/slot/overlays/README"
	cp "$here/board/config.txt" "$t/slot/"; echo "root=@ROOT@ ro" > "$t/slot/cmdline.txt"
	pack
}
pack() { (cd "$t/slot" && rm -f SHA256SUMS && find . -type f ! -name SHA256SUMS -exec sha256sum {} + > "$t/sums"; mv "$t/sums" SHA256SUMS); tar -C "$t/slot" -cf "$t/u.tar" .; }

fresh
ok "starts on a" '[ "$(up status | head -n1)" = "running a, normal a" ]'
ok "nothing on trial" '! up trying'
mkdir -p "$t/wifi"; echo "home Connected" > "$t/status"
ok "installs" 'up install < "$t/u.tar" >/dev/null'
ok "comes back to the home Wi-Fi" '[ "$(cat "$t/wifi/next")" = home ]'
ok "system b written" 'head -c 1234567 "$t/part3" | cmp -s - "$t/slot/rootfs.squashfs"'
ok "system a untouched" 'cmp -s -n 3000000 "$t/part2" /dev/zero'
ok "old start-up files untouched" '[ "$(cat "$t/boot/a/kernel8.img")" = old ]'
ok "new start-up files in b" '[ "$(cat "$t/boot/b/kernel8.img")" = new ]'
ok "b starts from its own part" 'grep -q "root=/dev/mmcblk0p3" "$t/boot/b/cmdline.txt"'
ok "a is still normal" 'grep -q "^os_prefix=a/" "$t/boot/config.txt"'
ok "b is the trial" 'grep -q "^os_prefix=b/" "$t/boot/tryboot.txt"'
echo "root=/dev/mmcblk0p3 ro" > "$t/cmdline"
ok "b is on trial" 'up trying'
ok "no update during a trial" '! up install < "$t/u.tar" 2>/dev/null'
ok "keep" 'up keep >/dev/null'
ok "b is normal now" '[ "$(up status | head -n1)" = "running b, normal b" ] && ! up trying'
ok "next one goes to a" 'up install < "$t/u.tar" >/dev/null && grep -q "^os_prefix=a/" "$t/boot/tryboot.txt" && grep -q mmcblk0p2 "$t/boot/a/cmdline.txt"'

fresh; echo changed >> "$t/slot/rootfs.squashfs"; tar -C "$t/slot" -cf "$t/u.tar" .
ok "damaged update refused" '! up install < "$t/u.tar" 2>/dev/null'
ok "damaged update changes nothing" '[ "$(cat "$t/boot/b/kernel8.img")" = old ] && [ ! -e "$t/boot/tryboot.txt" ] && cmp -s -n 3000000 "$t/part3" /dev/zero'
fresh; head -c 500000 "$t/u.tar" > "$t/cut.tar"
ok "cut-off update refused" '! up install < "$t/cut.tar" 2>/dev/null && [ ! -e "$t/boot/tryboot.txt" ]'
fresh; rm "$t/slot/config.txt"; pack
ok "missing file refused" '! up install < "$t/u.tar" 2>/dev/null && [ "$(cat "$t/boot/b/kernel8.img")" = old ]'

wifi() { PATH=$bin WIFI=$t/wifi TYPED=$t/w.txt busybox sh "$here/board/overlay/usr/sbin/tina-wifi" conf "$1" > "$t/w.conf"; }
cp "$here/board/wifi.txt" "$t/w.txt"; wifi home
ok "empty wifi.txt adds nothing" '! grep -q ssid "$t/w.conf"'
ok "hotspot mode is disabled" '! PATH=$bin busybox sh "$here/board/overlay/usr/sbin/tina-wifi" hotspot 2>/dev/null'
printf 'name=My "Home" $5\r\npassword=pa ss=w$rd\r\n' > "$t/w.txt"; wifi home
ok "odd names survive" 'grep -q "ssid=4d792022486f6d6522202435$" "$t/w.conf"'
ok "scrambled password only" 'grep -qE "^	psk=[0-9a-f]+$" "$t/w.conf" && ! grep -q "w.rd" "$t/w.conf"'
printf 'name=one\npassword=password1\n' > "$t/wifi/home1"; printf 'name=two\npassword=\n' > "$t/wifi/home2"; wifi home
ok "every home network is there" '[ "$(grep -c "^network" "$t/w.conf")" = 3 ]'
ok "home1 has top priority" 'grep -q "priority=10" "$t/w.conf" && grep -q "key_mgmt=WPA-PSK" "$t/w.conf"'
ok "open network" '[ "$(grep -c "key_mgmt=NONE" "$t/w.conf")" = 1 ]'
: > "$t/wifi/no-boot"; wifi home
ok "no-boot suppresses boot wifi.txt" '[ "$(grep -c "^network" "$t/w.conf")" = 2 ] && ! grep -q "4d792022486f6d6522202435" "$t/w.conf"'
rm -f "$t/wifi/no-boot"
cat > "$t/scan.raw" <<'EOF'
BSS aa:bb:cc:dd:ee:01(on wlan0)
	signal: -72.00 dBm
	capability: ESS Privacy
	SSID: Garage WiFi
BSS aa:bb:cc:dd:ee:02(on wlan0)
	signal: -48.00 dBm
	capability: ESS
	RSN:	 * Version: 1
	SSID: Garage WiFi
BSS aa:bb:cc:dd:ee:03(on wlan0)
	signal: -60.00 dBm
	capability: ESS
	SSID: OpenCafe
BSS aa:bb:cc:dd:ee:04(on wlan0)
	signal: -50.00 dBm
	capability: ESS
	SSID: 
EOF
ok "wifi scan parses, deduplicates, and sorts" 'out=$(PATH=$bin busybox sh "$here/board/overlay/usr/sbin/tina-wifi" scan-parse < "$t/scan.raw"); [ "$(printf "%s\n" "$out" | wc -l)" = 2 ] && [ "$(printf "%s\n" "$out" | head -n1)" = "$(printf -- "-48\t1\tGarage WiFi")" ] && [ "$(printf "%s\n" "$out" | tail -n1)" = "$(printf -- "-60\t0\tOpenCafe")" ]'
# the app, or the plain screen if it can't stay up
mkdir -p "$t/app" "$t/fake" "$t/run"
printf '#!/bin/sh\nexit 1\n' > "$t/app/tina"
printf '#!/bin/sh\necho plain\n' > "$t/fake/tina-hello"
chmod +x "$t/app/tina" "$t/fake/tina-hello"
app() { PATH=$t/fake:$bin RUN=$t/run APP=$t/app busybox sh "$here/board/overlay/usr/sbin/tina-run"; }
ok "a broken app is tried three times" 'app; app; [ -z "$(app)" ]'
ok "then the plain screen" '[ "$(app)" = plain ]'
# the lamp, on a pretend dimmer
mkdir -p "$t/chip/pwm0" "$t/data"; printf "#!/bin/sh\n" > "$t/fake/killall"; chmod +x "$t/fake/killall"
lamp() { PATH=$t/fake:$bin RUN=$t/run CHIP=$t/chip FILE=$t/data/lamp busybox sh "$here/board/overlay/usr/sbin/tina-lamp" "$@"; }
ok "lamp try" 'lamp try 40 && [ "$(cat "$t/chip/pwm0/duty_cycle")" = 2000000 ] && [ "$(cat "$t/chip/pwm0/period")" = 5000000 ]'
ok "lamp keep, backwards too" 'lamp keep 60 0 && [ "$(cat "$t/data/lamp")" = "200 60 0" ]'
ok "lamp refuses nonsense" '! lamp keep 5 5 2>/dev/null && ! lamp keep 101 0 2>/dev/null && ! lamp try x 2>/dev/null && ! lamp keep 1 2 9 2>/dev/null && [ "$(cat "$t/data/lamp")" = "200 60 0" ]'
ok "lamp forget" 'lamp forget && [ ! -e "$t/data/lamp" ]'
# the Update button's part, against a pretend GitHub
for a in curl openssl flock timeout; do [ -e "$bin/$a" ] || ln -s "$(command -v $a)" "$bin/$a"; done
web=$t/web; mkdir -p "$web/releases/latest/download" "$web/releases/download/dev-latest" "$web/releases/download/v0.2.0" "$t/run"
python3 "$here/test_github.py" "$web" "$t/port" & server=$!
trap 'kill $server 2>/dev/null; rm -rf "$t"' EXIT
until [ -s "$t/port" ]; do sleep 0.1; done
openssl genpkey -algorithm ed25519 -out "$t/ours.key" 2>/dev/null; openssl pkey -in "$t/ours.key" -pubout -out "$t/ours.pub"
openssl genpkey -algorithm ed25519 -out "$t/other.key" 2>/dev/null
printf '0.1.0\nbuilt some day\n' > "$t/version"; echo "home Connected" > "$t/status"
printf '#!/bin/sh\n[ -e "%s/noapp" ] || echo 123\n' "$t" > "$t/fake/pidof"; chmod +x "$t/fake/pidof"
get() { PATH=$t/fake:$bin PIDOF=$t/fake/pidof REPO=http://127.0.0.1:$(cat "$t/port") ONLY==http KEY=$t/ours.pub VERSION=$t/version DIR=$t/dl RUN=$t/run PACE=${PACE:-0.05} \
	BOOT=$t/boot CARD=$t/part CMDLINE=$t/cmdline WORK=$t/work WIFI=$t/wifi STATUS=$t/status "$t/sbin/tina-update" "$@"; }
mkdir "$t/sbin"; { echo "#!$bin/sh"; tail -n +2 "$here/board/overlay/usr/sbin/tina-update"; } > "$t/sbin/tina-update"; chmod +x "$t/sbin/tina-update"
says() { cat "$t/run/update"; }
notes() { printf 'version=%s\nchannel=%s\nsize=%s\nsha256=%s\nnote=%s\n' "$2" "$1" "$(wc -c < "$t/u.tar")" "$(sha256sum < "$t/u.tar" | cut -c 1-64)" "${3:-}"; }
sign() { openssl pkeyutl -sign -inkey "$1" -rawin -in "$2" -out "$t/sig"; { openssl base64 -A -in "$t/sig"; echo; cat "$2"; } > "$3"; }
dev=$web/releases/download/dev-latest/update.signed stable=$web/releases/latest/download/update.signed tar=$web/releases/download/v0.2.0/update.tar
fresh; cp "$t/u.tar" "$tar"
ok "nothing out yet" 'get look stable && [ "$(says)" = "nothing stable" ]'
notes dev 0.2.0 "Map and more" > "$t/n"; sign "$t/ours.key" "$t/n" "$dev"
ok "a new dev version" 'get look dev && [ "$(says)" = "ready 0.2.0 2 Map and more" ]'
ok "still no stable one" 'get look stable && [ "$(says)" = "nothing stable" ]'
cp "$dev" "$stable"
ok "a dev version can't pass for stable" '! get look stable 2>/dev/null && [ "$(says)" = "failed That update isn'"'"'t signed by us" ]'
sign "$t/other.key" "$t/n" "$dev"
ok "someone else's signature" '! get look dev 2>/dev/null && says | grep -q "^failed.*signed" && ! get get dev 2>/dev/null && [ ! -e "$t/boot/tryboot.txt" ]'
sign "$t/ours.key" "$t/n" "$dev"; sed -i 's/^version=.*/version=0.9.0/' "$dev"
ok "changed after signing" '! get look dev 2>/dev/null'
head -c 40 "$dev" > "$t/x"; mv "$t/x" "$dev"; ok "cut-off notes" '! get look dev 2>/dev/null'
: > "$dev"; ok "empty notes" '! get look dev 2>/dev/null'
head -c 9000 /dev/urandom > "$dev"; ok "rubbish" '! get look dev 2>/dev/null'
notes dev '0.2.0;reboot' > "$t/n2"; sign "$t/ours.key" "$t/n2" "$dev"; ok "an odd version number" '! get look dev 2>/dev/null'
notes dev 0.1.0 > "$t/n2"; sign "$t/ours.key" "$t/n2" "$dev"; ok "the one it has" 'get look dev && [ "$(says)" = "none 0.1.0" ]'
ok "no internet" '! REPO= PATH=$t/fake:$bin ONLY==http KEY=$t/ours.pub VERSION=$t/version DIR=$t/dl RUN=$t/run REPO=http://127.0.0.1:1 "$t/sbin/tina-update" look dev 2>/dev/null && [ "$(says)" = "failed Couldn'"'"'t reach GitHub" ]'
ok "only secure connections" '! REPO=http://127.0.0.1:$(cat "$t/port") PATH=$t/fake:$bin KEY=$t/ours.pub VERSION=$t/version DIR=$t/dl RUN=$t/run "$t/sbin/tina-update" look dev 2>/dev/null'
sign "$t/ours.key" "$t/n" "$dev"; get look dev
ok "get says its channel" '! get get stable 2>/dev/null && ! get get other 2>/dev/null'
get look dev; : > "$web/asked"
ok "gets and installs" 'get get dev && [ "$(says)" = "restarting 0.2.0" ] && head -c 1234567 "$t/part3" | cmp -s - "$t/slot/rootfs.squashfs" && grep -q "^os_prefix=b/" "$t/boot/tryboot.txt"'
ok "leaves no download behind" '! ls "$t/dl" | grep -q part$'
ok "a is still normal after it" 'grep -q "^os_prefix=a/" "$t/boot/config.txt"'
echo "root=/dev/mmcblk0p3 ro" > "$t/cmdline"; cp "$t/version" "$t/was"; printf '0.2.0\nbuilt later\n' > "$t/version"
ok "says it is being tried" 'get after && [ "$(says)" = "trying 0.2.0" ]'
ok "no other one during that" '! get get dev 2>/dev/null'
get after; echo "10.1" > "$t/run/tina-first-picture"; echo "home Looking for home Wi-Fi" > "$t/status"
ok "not kept without Wi-Fi" '! PACE=0.005 get prove && grep -q "^os_prefix=a/" "$t/boot/config.txt"'
echo "home Connected" > "$t/status"; touch "$t/noapp"
ok "not kept without the app" '! PACE=0.005 get prove && grep -q "^os_prefix=a/" "$t/boot/config.txt"'
rm "$t/noapp"
printf '#!/bin/sh\necho $$\n' > "$t/fake/pidof"; ok "not kept when the app keeps starting over" '! PACE=0.005 get prove'
printf '#!/bin/sh\necho 123\n' > "$t/fake/pidof"
echo "home Not connected" > "$t/status"
ok "kept when Wi-Fi is idle (no saved network)" 'get prove >/dev/null && grep -q "^os_prefix=b/" "$t/boot/config.txt" && [ "$(says)" = "done 0.2.0" ] && [ ! -e "$t/dl/trying" ]'
fresh; cp "$t/u.tar" "$tar"; notes dev 0.2.0 > "$t/n"; sign "$t/ours.key" "$t/n" "$dev"; get look dev; get get dev
echo "root=/dev/mmcblk0p3 ro" > "$t/cmdline"; printf '0.2.0\nbuilt later\n' > "$t/version"; get after; echo "10.1" > "$t/run/tina-first-picture"; echo "home Connected" > "$t/status"
ok "kept when it all works" 'get prove >/dev/null && grep -q "^os_prefix=b/" "$t/boot/config.txt" && [ "$(says)" = "done 0.2.0" ] && [ ! -e "$t/dl/trying" ]'
fresh; cp "$t/u.tar" "$tar"; cp "$t/was" "$t/version"; notes dev 0.2.0 > "$t/n"; sign "$t/ours.key" "$t/n" "$dev"; get look dev; echo 0.2.0 > "$t/dl/trying"
ok "tells when the old one is back" 'get after && says | grep -q "^failed 0.2.0 didn.t finish" && [ ! -e "$t/dl/trying" ]'
get look dev; touch "$web/drops"; : > "$web/asked"
ok "goes on after being cut off" 'get get dev && [ "$(says)" = "restarting 0.2.0" ] && [ "$(grep -c "bytes=" "$web/asked")" -ge 2 ]'
fresh; cp "$t/u.tar" "$tar"; notes dev 0.2.0 > "$t/n"; sign "$t/ours.key" "$t/n" "$dev"; get look dev
rm -f "$web/drops"; touch "$web/slow"
ok "reports size and download speed" 'PACE=0.1 get get dev & p=$!; seen=""; i=0; while kill -0 $p 2>/dev/null && [ $i -lt 50 ]; do s=$(says 2>/dev/null || true); case "$s" in getting\ 0.2.0\ *) seen="$s" ;; esac; sleep 0.05; i=$((i + 1)); done; wait $p && echo "$seen" | grep -qE "^getting 0\.2\.0 [0-9]+ [0-9]+ [1-9][0-9]* [1-9][0-9]*$"'
rm -f "$web/slow"
fresh; cp "$t/u.tar" "$tar"; notes dev 0.2.0 > "$t/n"; sign "$t/ours.key" "$t/n" "$dev"; get look dev
head -c 900000 "$t/u.tar" > "$web/short"; mv "$web/short" "$tar"; rm -f "$web/drops"
ok "a file that is too short" '! get get dev 2>/dev/null && [ "$(says)" = "failed The download was damaged" ] && [ ! -e "$t/boot/tryboot.txt" ]'
head -c "$(wc -c < "$t/u.tar")" /dev/urandom > "$tar"
ok "another file of the same size" '! get get dev 2>/dev/null && [ "$(says)" = "failed The download was damaged" ] && [ ! -e "$t/boot/tryboot.txt" ] && cmp -s -n 3000000 "$t/part3" /dev/zero'
rm "$tar"; ok "a file that is gone" '! get get dev 2>/dev/null && [ "$(says)" = "failed The download stopped" ]'
cp "$t/u.tar" "$tar"; notes stable 0.2.0 > "$t/n"; sign "$t/ours.key" "$t/n" "$stable"
ok "the same file as stable" 'get look stable && get get stable && [ "$(says)" = "restarting 0.2.0" ]'

# --- tina-bt: scan parser and bond state ---
bt_in='Device 6C:4A:85:10:22:99 Ford SYNC
Device AA:BB:CC:DD:EE:FF AA-BB-CC-DD-EE-FF
Device 11:22:33:44:55:66 11:22:33:44:55:66
Device 02:00:4e:e5:9e:b3 BP-4E9B
Device 02:00:11:22:33:44 BluePilot
Device 02:00:4E:E5:9E:B3 BP-4E9B'
bt_out=$(printf '%s\n' "$bt_in" | "$here/board/overlay/usr/sbin/tina-bt" scan-parse)
ok "tina-bt prioritizes BP-XXXX and drops nameless MACs" '[ "$(printf "%s\n" "$bt_out" | wc -l | tr -d " ")" = "3" ] && [ "$(printf "%s\n" "$bt_out" | sed -n 1p)" = "$(printf "2\t02:00:4E:E5:9E:B3\tBP-4E9B")" ] && [ "$(printf "%s\n" "$bt_out" | sed -n 2p)" = "$(printf "1\t02:00:11:22:33:44\tBluePilot")" ]'
ok "tina-bt forget clears saved bond" 'printf "name=BP-4E9B\n" > "$t/bond"; mkdir -p "$t/hci0"; BT_STATE="$t/bt-state" BT_BOND="$t/bond" BT_HCI="$t/hci0" "$here/board/overlay/usr/sbin/tina-bt" forget && [ ! -e "$t/bond" ] && [ "$(cat "$t/bt-state")" = "ready Ready" ]'

# --- comma/bp_rfcomm_bridge.py: JSON-RPC bridge & standalone fallback ---
ok "comma RFCOMM bridge forwards HTTP and falls back cleanly" 'python3 - "$here/comma/bp_rfcomm_bridge.py" << "PY"
import http.server, json, socket, subprocess, sys, threading, time

class MockSrv(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"state": {"v_mph": 42.5}, "age_s": 0.1}).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0); req = json.loads(self.rfile.read(n))
        body = json.dumps({"error": "nothing to change"} if "paused" not in req else {"seq": 1}).encode()
        self.send_response(400 if "paused" not in req else 202); self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *_a): pass

srv = http.server.HTTPServer(("127.0.0.1", 0), MockSrv)
http_port = srv.server_address[1]
threading.Thread(target=srv.serve_forever, daemon=True).start()
s = socket.socket(); s.bind(("127.0.0.1", 0)); tcp_port = s.getsockname()[1]; s.close()
proc = subprocess.Popen([sys.executable, sys.argv[1], "--tcp", str(tcp_port), "--upstream", f"http://127.0.0.1:{http_port}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    c = None
    for _ in range(30):
        try: c = socket.create_connection(("127.0.0.1", tcp_port), timeout=1); break
        except OSError: time.sleep(0.05)
    assert c is not None
    c.sendall(b"{\"id\":1,\"op\":\"state\"}\n")
    r1 = json.loads(c.recv(4096).decode().splitlines()[0])
    assert r1["id"] == 1 and r1["code"] == 200 and r1["body"]["state"]["v_mph"] == 42.5
    c.sendall(b"{\"id\":2,\"op\":\"control\",\"body\":{\"pin\":\"1234\"}}\n")
    r2 = json.loads(c.recv(4096).decode().splitlines()[0])
    assert r2["id"] == 2 and r2["code"] == 400 and "nothing to change" in r2["body"]["error"]
    c.sendall(b"{\"id\":3,\"op\":\"version\"}\n")
    r3 = json.loads(c.recv(4096).decode().splitlines()[0])
    assert r3["id"] == 3 and r3["code"] == 200 and r3["body"]["version"] == "0.10.1"
    c.close()
finally:
    proc.terminate(); proc.wait(timeout=3); srv.shutdown()
PY'

# --- BluePilot's alerts and lane changes go along ---
ok "the add-on passes on alerts, lane changes and the green light" 'python3 -B - "$here/comma/bp_rfcomm_bridge.py" << "PY"
import importlib.util, sys
from types import SimpleNamespace as N
spec = importlib.util.spec_from_file_location("bridge", sys.argv[1]); b = importlib.util.module_from_spec(spec); sys.modules["bridge"] = b; spec.loader.exec_module(b)
its = {"speedMps": 20.0, "accelMps2": 0.0, "steeringDeg": 0.0, "brakeLights": False, "leftBlindspot": True, "rightBlindspot": False}
frame = {"car": its, "assist": {"setSpeedKph": 80, "status": "engaged"}, "reverse": False, "path": {"x": [], "y": []}, "lanes": [], "edges": [], "leads": [],
         "speedLimit": None, "hybrid": {}, "roadName": ""}
def words(**more): return b.BluePilotFeed()._words({**frame, **more}, N(gearShifter="drive"), N(action=N(desiredAcceleration=0.0)), 1e9)
assert not {"alert", "lane_change", "notice"} & words().keys()                          # an older BluePilot, or nothing to say
assert not {"alert", "lane_change", "notice"} & words(alert=None, laneChange=None, e2eAlert=None).keys()
d = words(alert={"title": "Car Detected\nin Blindspot", "detail": None, "status": "prompt", "size": "small", "event": "laneChangeBlocked", "steerRequired": False},
          laneChange="left", laneChangeState="preLaneChange")
assert d["alert"] == {"title": "Car Detected in Blindspot", "detail": "", "status": "prompt", "size": "small", "event": "laneChangeBlocked"}, d
assert d["lane_change"] == {"to": "left", "state": "preLaneChange"} and words(e2eAlert="greenLight")["notice"] == "greenLight"
class Feed: state = staticmethod(lambda: d)
class Ours: call = staticmethod(lambda op, body: (200, {"state": {"alert": {"title": "old"}, "target_mph": 40}, "age_s": 0.1}))
s = b.whole_state(Ours, Feed)[1]["state"]
assert s["alert"] is d["alert"] and s["target_mph"] == 40
PY'

ok "the add-on passes on how the comma is doing, and its bookmark" 'python3 -B - "$here/comma/bp_rfcomm_bridge.py" << "PY"
import importlib.util, json, sys, types
from types import SimpleNamespace as N
spec = importlib.util.spec_from_file_location("bridge", sys.argv[1]); b = importlib.util.module_from_spec(spec); sys.modules["bridge"] = b; spec.loader.exec_module(b)
clock = [100.0]; b.time = N(monotonic=lambda: clock[0])
nan = float("nan")
said = lambda **more: N(**{**dict(cpuUsagePercent=[43, 11], gpuUsagePercent=7, memoryUsagePercent=49, cpuTempC=[61.26, 64.0], gpuTempC=[], memoryTempC=nan, maxTempC=71.0,
                          fanSpeedPercentDesired=30, thermalStatus="ok", deviceType="mici"), **more})
class Source:
    latest = {}
    def __init__(self, services): assert services == ("deviceState",)
    def poll(self): pass
feed = b.BluePilotFeed(); c = b.CommaItself(feed)
feed._failed = True
assert c.read()[0] == 501 and c.bookmark()[0] == 404                # a BluePilot without any of this
feed._make = Source
assert c.read()[0] == 503                                           # not a word yet
Source.latest["deviceState"] = said()
code, d = c.read()
assert code == 200 and d["cores"] == [43, 11] and d["cpu_c"] == 64.0 and d["stops_c"] == 100 and d["heat"] == 0, d
assert "gpu_c" not in d and "memory_c" not in d; json.dumps(d, allow_nan=False)
clock[0] += 5; assert c.read()[0] == 503                            # it stopped: nothing old passes for now
Source.latest["deviceState"] = said(deviceType="tizi", thermalStatus="overheated"); d = c.read()[1]
assert d["stops_c"] == 96 and d["heat"] == 1
Source.latest["deviceState"] = N(); assert c.read()[0] == 501       # a BluePilot that changed
asked = []
for name in ("bluepilot", "bluepilot.system", "bluepilot.system.bluetooth"): sys.modules[name] = types.ModuleType(name)
assert c.bookmark()[0] == 404
sys.modules["bluepilot.system.bluetooth"].phone_bookmark = N(request=lambda: asked.append(1) or len(asked) < 2)
assert c.bookmark()[0] == 200 and c.bookmark()[0] == 200 and len(asked) == 1  # one for one moment
clock[0] += 3; assert c.bookmark()[0] == 500
PY'

# --- the add-on's lock: only a device paired with BluePilot, once one has been here ---
python3 -c "import cryptography" 2>/dev/null && ok "the add-on locks with the pairing, and then lets nobody else in" 'python3 -B - "$here/comma/bp_rfcomm_bridge.py" "$t" << "PY"
import importlib.util, json, os, socket, struct, sys, threading, zlib
spec = importlib.util.spec_from_file_location("bridge", sys.argv[1]); b = importlib.util.module_from_spec(spec); sys.modules["bridge"] = b; spec.loader.exec_module(b)
d = os.path.join(sys.argv[2], "lock"); os.mkdir(d); key, other = b"k" * 32, b"x" * 32
pairing = os.path.join(d, "bond-1.json"); open(pairing, "w").close()
json.dump({"folder": d, "keys": [{"id": "1", "file": pairing, "key": key.hex()}]}, open(os.path.join(d, "keys.json"), "w"))
keys = b.Keys(os.path.join(d, "keys.json"))
class Feed:
    def state(self): return {"v_mph": 42.5}
def link():
    ours, theirs = socket.socketpair(); ours.settimeout(3)
    threading.Thread(target=b.handle_client, args=(theirs, "test", b.UpstreamHttp(""), Feed(), keys), daemon=True).start()
    return ours, ours.makefile("rb")
def plain():
    c, f = link(); c.sendall(b"{\"id\":1,\"op\":\"state\"}\n"); return f.readline()
def sealed(k, again=False):
    c, f = link(); mine = os.urandom(16)
    c.sendall(json.dumps({"id": 1, "op": "hello", "nonce": mine.hex()}).encode() + b"\n")
    hello = mine + bytes.fromhex(json.loads(f.readline())["body"]["nonce"])
    out, back = b.Seal._gcm(k, b"to comma", hello), b.Seal._gcm(k, b"to screen", hello)
    shut = out.encrypt(bytes(12), b"{\"id\":2,\"op\":\"state\"}", None); shut = b"S" + struct.pack("<I", len(shut)) + shut
    c.sendall(shut); head = f.read(5)
    if not head: return None
    said = zlib.decompressobj().decompress(back.decrypt(bytes(12), f.read(struct.unpack("<I", head[1:])[0]), None))
    if again: c.sendall(shut); assert f.read(1) == b""  # the same message a second time
    return json.loads(said)["body"]["state"]["v_mph"]
assert json.loads(plain())["code"] == 200          # before any screen that can: as it was
assert sealed(other) is None and not keys.locked() # not paired
assert sealed(key, again=True) == 42.5 and keys.locked()
assert plain() == b""                               # and now the open way is shut
os.unlink(pairing); assert keys.read() == []        # BluePilot forgot it
PY'

# --- comma/server ---
ok "our server" 'python3 -B "$here/comma/tests/test_server.py" >"$t/said" 2>&1 || { cat "$t/said"; false; }'
ok "Eco after a start" 'python3 -B "$here/comma/tests/test_auto_eco.py" >"$t/said" 2>&1 || { cat "$t/said"; false; }'

# --- comma/install.sh: compatibility check, headless install/upgrade/dry-run/uninstall, and JSON output ---
ok "comma installer headless check, dry-run, install, idempotent noop, upgrade, and uninstall" 'python3 - "$here/comma/install.sh" "$here/comma" "$t" << "PY"
import json, os, shutil, subprocess, sys

installer, src_dir, tmp = sys.argv[1:]
dest = os.path.join(tmp, "companion-bt")
op_dir = os.path.join(tmp, "openpilot")
params = os.path.join(tmp, "params")
bp_bt = os.path.join(tmp, "bp-bt")
sd_dir = os.path.join(tmp, "systemd")
srv, data = os.path.join(tmp, "comma-srv"), os.path.join(tmp, "comma-data")
os.makedirs(data)
os.makedirs(os.path.join(op_dir, "common"), exist_ok=True)
os.makedirs(os.path.join(op_dir, "bluepilot", "system", "bluetooth"), exist_ok=True)
os.makedirs(params, exist_ok=True)
open(os.path.join(op_dir, "common", "version.h"), "w").write("#define COMMA_VERSION \"0.9.8-bp8\"\n")

env = dict(os.environ, BP_DEST=dest, BP_OPENPILOT=op_dir, BP_PARAMS=params,
           BP_BT_STATE_DIR=bp_bt, BP_SYSTEMD_DIR=sd_dir, BP_SERVER_DEST=srv, BP_DATA=data, BP_AICBM_LOADS="true", BP_NO_SYSTEMCTL="1", BP_ALLOW_NO_BT_SOCKET="1")

def run(*args, extra_env=None):
    e = dict(env, **(extra_env or {}))
    p = subprocess.run(["bash", installer, *args], capture_output=True, text=True, env=e)
    return p.returncode, json.loads(p.stdout) if "--json" in args and p.stdout.strip() else p.stdout

# 1. Headless compatibility check (read-only)
rc, d = run("--headless", "--check", "--source", src_dir, "--json")
assert rc == 0 and d["ok"] and d["compatible"] and d["action"] == "check"
assert d["bluepilot"]["native_ble"] is True and d["bluepilot"]["version"] == "0.9.8-bp8"
assert d["addon"]["installed"] is False and d["addon"]["version_relation"] == "new_install"
assert not os.path.exists(dest)

# 2. Dry-run install leaves filesystem untouched
rc, d = run("--headless", "--install", "--dry-run", "--source", src_dir, "--json")
assert rc == 0 and d["ok"] and d["dry_run"] and d["action"] == "dry_run"
assert not os.path.exists(dest) and not os.path.exists(os.path.join(bp_bt, "enabled"))

# 3. Real headless install
rc, d = run("--headless", "--install", "--source", src_dir, "--json")
assert rc == 0 and d["ok"] and d["action"] == "install"
assert os.path.isfile(os.path.join(dest, "bp_rfcomm_bridge.py"))
assert open(os.path.join(dest, "VERSION")).read().strip() == "0.10.1"
assert open(os.path.join(bp_bt, "enabled")).read().strip() == "1"
assert open(os.path.join(bp_bt, "live-preview")).read().strip() == "1"
assert os.path.isfile(os.path.join(sd_dir, "bp-companion-rfcomm.service"))

# 4. Idempotent re-run is a clean noop (exit 0)
rc, d = run("--headless", "--install", "--source", src_dir, "--json")
assert rc == 0 and d["ok"] and d["action"] == "noop" and d["addon"]["version_relation"] == "up_to_date"

# 5. Simulated older installed version triggers upgrade
open(os.path.join(dest, "VERSION"), "w").write("0.3.0\n")
rc, d = run("--headless", "--install", "--source", src_dir, "--json")
assert rc == 0 and d["ok"] and d["action"] == "upgrade"
assert open(os.path.join(dest, "VERSION")).read().strip() == "0.10.1"

# 6. Broken/incompatible candidate file is rejected (exit 3) without clobbering installed file
bad_src = os.path.join(tmp, "bad_src")
shutil.copytree(src_dir, bad_src, dirs_exist_ok=True)
open(os.path.join(bad_src, "bp_rfcomm_bridge.py"), "w").write("def broken(:\n")
rc, d = run("--headless", "--install", "--force", "--source", bad_src, "--json")
assert rc == 3 and not d["ok"] and not d["compatible"]
assert open(os.path.join(dest, "VERSION")).read().strip() == "0.10.1"

# 7. Headless uninstall removes add-on & unit while leaving openpilot intact
rc, d = run("--headless", "--uninstall", "--json")
assert rc == 0 and d["ok"] and d["action"] == "uninstall"
assert not os.path.exists(dest)
assert not os.path.exists(os.path.join(sd_dir, "bp-companion-rfcomm.service"))
assert os.path.isdir(op_dir)
assert sorted(os.listdir(srv)) == ["control.pin"]  # the driver keeps the PIN
assert not os.path.exists(os.path.join(sd_dir, "bp-companion-server.service"))

# 8. As on the comma: / is read-only until it is remounted, and systemctl can switch nothing off before that
fake, running = os.path.join(tmp, "comma-bin"), os.path.join(tmp, "comma-runs")
unit, wants = os.path.join(sd_dir, "bp-companion-rfcomm.service"), os.path.join(sd_dir, "multi-user.target.wants")
link = os.path.join(wants, "bp-companion-rfcomm.service")
os.makedirs(fake); os.makedirs(wants)
for name, body in {
    "sudo": "[ \"$1\" = -n ] && shift; exec \"$@\"",
    "findmnt": "[ -w \"$BP_SYSTEMD_DIR\" ] && echo rw,relatime || echo ro,relatime",
    "mount": "case \"$*\" in *remount,rw*) m=755 ;; *) m=555 ;; esac; chmod $m \"$BP_SYSTEMD_DIR\" \"$BP_SYSTEMD_DIR/multi-user.target.wants\"",
    "pgrep": "exit 1", "tmux": "exit 0",
    "systemctl": "case \"$1\" in is-active) [ -e \"$RUNNING\" ] ;; stop) [ -n \"${STUCK:-}\" ] || rm -f \"$RUNNING\" ;; disable) [ -w \"$BP_SYSTEMD_DIR\" ] || exit 1; case \"$*\" in *--now*) rm -f \"$RUNNING\" ;; esac ;; esac",
}.items():
    with open(os.path.join(fake, name), "w") as f: f.write("#!/bin/bash\n" + body + "\n")
    os.chmod(os.path.join(fake, name), 0o755)
comma = dict(BP_NO_SYSTEMCTL="0", RUNNING=running, PATH=fake + os.pathsep + os.environ["PATH"])
def lay(files):
    os.chmod(sd_dir, 0o755); os.chmod(wants, 0o755)
    open(running, "w").close()
    if not os.path.islink(link): os.symlink(unit, link)
    if files:
        os.makedirs(dest, exist_ok=True); shutil.copy(os.path.join(src_dir, "bp_rfcomm_bridge.py"), dest); open(unit, "w").close()
    os.chmod(wants, 0o555); os.chmod(sd_dir, 0o555)
for files in (True, False):  # False: what an uninstall before 0.6.1 left behind
    lay(files)
    rc, d = run("--headless", "--uninstall", "--json", extra_env=comma)
    assert rc == 0 and d["ok"] and d["action"] == "uninstall", (files, rc, d)
    assert not any(map(os.path.lexists, (running, unit, link, dest))), files
    assert os.geteuid() == 0 or not os.access(sd_dir, os.W_OK)  # read-only again
lay(True)
rc, d = run("--headless", "--uninstall", "--json", extra_env=dict(comma, STUCK="1"))
assert rc == 1 and not d["ok"] and os.path.exists(dest) and os.path.exists(unit)
os.chmod(sd_dir, 0o755); os.chmod(wants, 0o755)

# 9. A fresh BluePilot with A-ICBM: two files that look, where the patch touches them, as it expects
def read(*at): return open(os.path.join(*at)).read()
def write(text, *at):
    os.makedirs(os.path.dirname(os.path.join(*at)), exist_ok=True)
    with open(os.path.join(*at), "w") as f: f.write(text)
def fresh():
    shutil.rmtree(dest, ignore_errors=True); shutil.rmtree(srv, ignore_errors=True)
    for f in os.listdir(sd_dir):
        if f.endswith(".service"): os.remove(os.path.join(sd_dir, f))
    files, name = {}, None
    for line in read(src_dir, "server", "aicbm_link.patch").splitlines():
        if line.startswith("--- a/"): name = line[6:]; files[name] = []
        elif line.startswith("@@"):
            start = int(line.split()[1][1:].split(",")[0])
            files[name] += ["# filler %d" % n for n in range(len(files[name]) + 1, start)]
        elif name and line[:1] in (" ", "-") and not line.startswith("--- "): files[name].append(line[1:])
        elif name and line == "": files[name].append("")
        elif line.startswith("diff "): name = None
    for name, lines in files.items(): write("\n".join(lines) + "\n", op_dir, name)
    write("", op_dir, "bluepilot/aicbm/scheduler.py")
    return {name: read(op_dir, name) for name in files}
def now(): return {name: read(op_dir, name) for name in clean}
go = ("--headless", "--install", "--source", src_dir, "--json")
clean = fresh(); assert len(clean) == 2
write("1", params, "IsOffroad")
rc, d = run(*go)  # without being asked for, the hook stays out
assert rc == 0 and d["aicbm_hook"] == "fits" and now() == clean, d
rc, d = run(*go, "--aicbm-hook")
assert rc == 0 and d["ok"] and d["aicbm_hook"] == "in" and now() != clean, d
pin = read(srv, "control.pin")
assert len(pin.strip()) == 4 and pin.strip().isdigit() and os.stat(os.path.join(srv, "control.pin")).st_mode & 0o77 == 0
assert all(read(srv, f) == read(src_dir, "server", f) for f in ("companion_server.py", "aicbm_link.py", "auto_eco.py"))
rc, d = run(*go, "--aicbm-hook"); assert rc == 0 and d["action"] == "noop", d
# one of our files changed: put right, though the version is the same, and the PIN stays
write("old", srv, "companion_map.py"); write("[]", srv, "favorites.json")
rc, d = run(*go); assert rc == 0 and d["action"] == "reinstall" and read(srv, "control.pin") == pin and read(srv, "companion_map.py") != "old"
# a BluePilot update takes the hook out: seen, and put back
for name, text in clean.items(): write(text, op_dir, name)
rc, d = run("--headless", "--check", "--source", src_dir, "--json"); assert rc == 0 and d["aicbm_hook"] == "fits"
rc, d = run(*go, "--aicbm-hook"); assert rc == 0 and d["aicbm_hook"] == "in"
# the truck is on: nothing happens
write("0", params, "IsOffroad"); had = now()
for args in (("--headless", "--uninstall", "--source", src_dir, "--json"), go + ("--force",)):
    rc, d = run(*args); assert rc == 1 and not d["ok"] and now() == had and os.path.exists(dest), d
write("1", params, "IsOffroad")
# all of it out again, BluePilot as it was; the PIN and the favorites stay, unless --purge
rc, d = run("--headless", "--uninstall", "--source", src_dir, "--json")
assert rc == 0 and now() == clean and not os.path.exists(dest) and sorted(os.listdir(srv)) == ["control.pin", "favorites.json"], (d, os.listdir(srv))
rc, d = run("--headless", "--uninstall", "--source", src_dir, "--json"); assert rc == 0 and d["action"] == "noop", d
rc, d = run("--headless", "--uninstall", "--purge", "--source", src_dir, "--json"); assert rc == 0 and not os.path.exists(srv), d
# A-ICBM does not load with it: out again, and the rest is installed
loads = os.path.join(tmp, "loads"); write("#!/bin/bash\n! grep -q ^COMPANION_LINK " + op_dir + "/bluepilot/aicbm/aicbm_daemon.py\n", loads); os.chmod(loads, 0o755)
rc, d = run(*go, "--aicbm-hook", extra_env=dict(BP_AICBM_LOADS=loads)); assert rc == 0 and d["aicbm_hook"] == "fits" and now() == clean and os.path.exists(dest), d
# another A-ICBM: the hook does not fit, the rest is installed
clean = fresh(); write("something else\n", op_dir, "bluepilot/aicbm/aicbm_daemon.py"); had = now()
rc, d = run(*go, "--aicbm-hook"); assert rc == 0 and d["aicbm_hook"] == "unfit" and now() == had and os.path.exists(os.path.join(srv, "companion_server.py")), d
# the server as it was started before: taken over with its PIN, other lines stay
clean = fresh()
write("#!/bin/bash\nkeep me\ntimeout 5 bash /data/companion/companion_autostart.sh || true\nexec x\n", data, "continue.sh"); os.chmod(os.path.join(data, "continue.sh"), 0o755)
write("4321\n", data, "hs2_icbm_dash.pin"); write("--live-state /a\n--control /b\n", data, "aicbm.extra_flags"); write("x", srv, "companion_autostart.sh"); write("[1]", srv, "favorites.json")
rc, d = run(*go)
assert rc == 0 and read(data, "continue.sh") == "#!/bin/bash\nkeep me\nexec x\n" and os.access(os.path.join(data, "continue.sh"), os.X_OK), d
assert read(srv, "control.pin") == "4321\n" and os.listdir(data) == ["continue.sh"] and read(srv, "favorites.json") == "[1]" and not os.path.exists(os.path.join(srv, "companion_autostart.sh"))
assert not any("4321" in c for c in d["changes"])
PY'
echo "$ran checks, $bad failed"; [ $bad = 0 ]
