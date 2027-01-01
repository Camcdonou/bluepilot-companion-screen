#!/usr/bin/env bash
# BluePilot Companion Screen — everything it needs on the comma, with one script
#
#   /data/companion-bt   the Bluetooth link to the screen, as a service
#   /data/companion      our own server (A-ICBM, the truck's gauges, map, settings), as a service
#   A-ICBM hook          a few lines in two of BluePilot's own files, so that A-ICBM and the server know each other.
#                        Asks first; without a terminal only with --aicbm-hook. A BluePilot update takes it out:
#                        run this again then.
# Everything but the hook is outside /data/openpilot and survives BluePilot updates.
#
# Human (interactive wizard):
#   curl -fsSL https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev/comma/install.sh | bash
#
# Headless / AI-agent usage:
#   ./comma/install.sh --headless --check --json
#   ./comma/install.sh --headless --install --json
#   ./comma/install.sh --headless --install --dry-run --json
#   ./comma/install.sh --headless --uninstall --json
#
# Exit codes:
#   0  Success (or compatible in --check mode)
#   1  Runtime or installation failure
#   2  Invalid CLI arguments
#   3  Compatibility check failed (refused to install)
set -euo pipefail

INSTALLER_VERSION="0.7.0"
DEST="${BP_DEST:-/data/companion-bt}"
OPENPILOT_DIR="${BP_OPENPILOT:-/data/openpilot}"
PARAMS_DIR="${BP_PARAMS:-/data/params/d}"
BP_BT_STATE_DIR="${BP_BT_STATE_DIR:-/data/bluepilot-bluetooth}"
SYSTEMD_DIR="${BP_SYSTEMD_DIR:-/etc/systemd/system}"
SERVICE="bp-companion-rfcomm.service"
SERVER_DEST="${BP_SERVER_DEST:-/data/companion}"
SERVER_SERVICE="bp-companion-server.service"
SERVER_FILES="companion_server.py companion_map.py offline.capnp offline.capnp.LICENSE aicbm_link.py auto_eco.py"
SERVER_KEPT="control.pin favorites.json auto_eco.on"   # the driver's own; only --purge removes them
DATA_DIR="${BP_DATA:-/data}"
AICBM_DAEMON="bluepilot/aicbm/aicbm_daemon.py"
REPO_REF="dev"
SOURCE_DIR=""
CHANNEL=128
UPSTREAM="http://127.0.0.1:8099"

ACTION=""          # "", "check", "install", "uninstall"
HEADLESS=0
AUTO_YES=0
DRY_RUN=0
FORCE=0
JSON_OUT=0
NO_COLOR=0
ADD_HOOK=0
PURGE=0
REMOUNTED_RO=0

usage() {
  cat <<'EOF'
BluePilot Companion Screen — Comma Add-on Installer

Usage:
  install.sh [OPTIONS]

Actions (default: interactive wizard on TTY, or --install with --headless):
  --check, --status       Check installed version & compatibility (read-only)
  --install               Install or upgrade everything the screen needs
  --uninstall, --remove   Stop and remove all of it, and take the A-ICBM hook out.
                          Keeps your control PIN, favorites and Eco switch
  --purge                 With --uninstall: remove those too
  --aicbm-hook            With --install: also add the A-ICBM hook without asking

Headless & AI-agent options:
  --headless              Non-interactive mode (no prompts, no color; implies --yes for explicit actions)
  -y, --yes               Skip confirmation prompts
  --dry-run               Preview compatibility & planned changes without modifying files
  --json                  Emit a single machine-readable JSON object to stdout
  --force                 Reinstall even if the same version is already installed
  --no-color              Disable ANSI terminal colors

Configuration options:
  --ref <branch|tag>      GitHub ref to fetch from when run standalone (default: dev)
  --source <dir>          Use local copy of the comma/ folder
  --psm <128-255>         BLE L2CAP CoC PSM (default: 128 / 0x0080)
  --upstream <url>        Local companion HTTP URL (default: http://127.0.0.1:8099)
  --version               Print installer version and exit
  -h, --help              Show this help and exit

Exit codes:
  0  Success (or compatible in --check)
  1  Runtime / installation error
  2  Invalid CLI argument
  3  Compatibility check failed

Examples:
  # Interactive walkthrough on comma:
  curl -fsSL https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev/comma/install.sh | bash

  # Headless compatibility check for an AI agent:
  ./comma/install.sh --headless --check --json

  # Headless install / upgrade:
  ./comma/install.sh --headless --install --json

  # Headless uninstall:
  ./comma/install.sh --headless --uninstall --json
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --check|--status) ACTION="check" ;;
    --install) ACTION="install" ;;
    --uninstall|--remove) ACTION="uninstall" ;;
    --headless|--non-interactive) HEADLESS=1; NO_COLOR=1 ;;
    -y|--yes) AUTO_YES=1 ;;
    --dry-run) DRY_RUN=1 ;;
    --force) FORCE=1 ;;
    --aicbm-hook) ADD_HOOK=1 ;;
    --purge) PURGE=1 ;;
    --json) JSON_OUT=1; NO_COLOR=1 ;;
    --no-color) NO_COLOR=1 ;;
    --ref)
      [ $# -ge 2 ] || { echo "Error: --ref requires a value" >&2; exit 2; }
      REPO_REF="$2"; shift ;;
    --source)
      [ $# -ge 2 ] || { echo "Error: --source requires a directory" >&2; exit 2; }
      SOURCE_DIR="$2"; shift ;;
    --psm|--channel)
      [ $# -ge 2 ] || { echo "Error: $1 requires an integer" >&2; exit 2; }
      CHANNEL="$2"; shift ;;
    --upstream)
      [ $# -ge 2 ] || { echo "Error: --upstream requires a URL" >&2; exit 2; }
      UPSTREAM="$2"; shift ;;
    --version) echo "$INSTALLER_VERSION"; exit 0 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1 (try --help)" >&2; exit 2 ;;
  esac
  shift
done

if ! echo "$CHANNEL" | grep -qE '^[0-9]+$' || [ "$CHANNEL" -lt 1 ] || [ "$CHANNEL" -gt 255 ]; then
  echo "Error: --psm must be an integer between 128 and 255" >&2
  exit 2
fi

if [ "$HEADLESS" -eq 1 ]; then
  [ -n "$ACTION" ] || ACTION="install"
  AUTO_YES=1
fi
if [ "$JSON_OUT" -eq 1 ] && [ -z "$ACTION" ]; then
  ACTION="check"
fi
if [ ! -t 1 ] || [ -n "${NO_COLOR_ENV:-}" ]; then
  NO_COLOR=1
fi

if [ "$NO_COLOR" -eq 0 ]; then
  C_RESET=$'\033[0m'; C_BOLD=$'\033[1m'; C_DIM=$'\033[2m'
  C_GREEN=$'\033[32m'; C_AMBER=$'\033[33m'; C_RED=$'\033[31m'; C_CYAN=$'\033[36m'
else
  C_RESET=""; C_BOLD=""; C_DIM=""; C_GREEN=""; C_AMBER=""; C_RED=""; C_CYAN=""
fi

TMPDIR_WORK=$(mktemp -d)
cleanup() {
  if [ "$REMOUNTED_RO" -eq 1 ]; then
    sudo mount -o remount,ro / 2>/dev/null || true
    REMOUNTED_RO=0
  fi
  rm -rf "$TMPDIR_WORK"
}
trap cleanup EXIT

say() { [ "$JSON_OUT" -eq 0 ] && printf '%s\n' "$*" || true; }
info() { [ "$JSON_OUT" -eq 0 ] && printf '%s[info]%s %s\n' "$C_CYAN" "$C_RESET" "$*" || true; }
ok_msg() { [ "$JSON_OUT" -eq 0 ] && printf '%s[ok]%s   %s\n' "$C_GREEN" "$C_RESET" "$*" || true; }
warn_msg() { [ "$JSON_OUT" -eq 0 ] && printf '%s[warn]%s %s\n' "$C_AMBER" "$C_RESET" "$*" || true; }
err_msg() { [ "$JSON_OUT" -eq 0 ] && printf '%s[err]%s  %s\n' "$C_RED" "$C_RESET" "$*" >&2 || true; }

# Pick Python 3 binary (prefer openpilot/AGNOS venv so cereal is importable)
PYTHON="${BP_PYTHON:-}"
if [ -z "$PYTHON" ]; then
  if [ -x /usr/local/venv/bin/python ]; then
    PYTHON="/usr/local/venv/bin/python"
  elif command -v python3 >/dev/null 2>&1; then
    PYTHON="$(command -v python3)"
  fi
fi

# Resolve candidate bridge source file (local sibling, --source, or GitHub raw)
SCRIPT_DIR=""
if [ -n "${BASH_SOURCE[0]:-}" ] && [ -f "${BASH_SOURCE[0]}" ]; then
  SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
fi
REPO_RAW="${BP_COMPANION_RAW:-}"
PKG="$TMPDIR_WORK/pkg"
CANDIDATE="$PKG/bp_rfcomm_bridge.py"
CANDIDATE_ORIGIN=""

fetch_candidate() {
  local from="" f sha
  mkdir -p "$PKG/server"
  if [ -n "$SOURCE_DIR" ]; then
    from="$SOURCE_DIR"
  elif [ -n "$SCRIPT_DIR" ] && [ -f "$SCRIPT_DIR/bp_rfcomm_bridge.py" ]; then
    from="$SCRIPT_DIR"
  fi
  if [ -n "$from" ]; then
    for f in bp_rfcomm_bridge.py server/aicbm_link.patch $(printf 'server/%s ' $SERVER_FILES); do
      cp "$from/$f" "$PKG/$f" 2>/dev/null || return 1
    done
    CANDIDATE_ORIGIN="$from"
    return 0
  fi
  command -v curl >/dev/null 2>&1 || return 1
  if [ -z "$REPO_RAW" ]; then
    # One commit for all files: GitHub hands out a branch's files up to some minutes old, each at its own age.
    sha=$(curl -fsSL -m 10 -H "Accept: application/vnd.github.sha" "https://api.github.com/repos/Camcdonou/bluepilot-companion-screen/commits/$REPO_REF" 2>/dev/null || true)
    printf '%s' "$sha" | grep -qE '^[0-9a-f]{40}$' || sha="$REPO_REF"
    REPO_RAW="https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/$sha"
  fi
  for f in bp_rfcomm_bridge.py server/aicbm_link.patch $(printf 'server/%s ' $SERVER_FILES); do
    curl -fsSL -m 30 "$REPO_RAW/comma/$f" -o "$PKG/$f" || return 1
  done
  CANDIDATE_ORIGIN="$REPO_RAW/comma"
}

# Run comprehensive environment, installed-version, and candidate compatibility inspection in Python.
INSPECT_JSON="$TMPDIR_WORK/inspect.json"
CHANGES_FILE="$TMPDIR_WORK/changes.txt"
: > "$CHANGES_FILE"

add_change() { printf '%s\n' "$1" >> "$CHANGES_FILE"; }

run_inspect() {
  local need_candidate="$1"
  local have_candidate=0
  if [ "$need_candidate" -eq 1 ]; then
    if fetch_candidate; then
      have_candidate=1
    fi
  fi

  if [ -z "$PYTHON" ] || [ ! -x "$PYTHON" ]; then
    cat > "$INSPECT_JSON" <<EOF
{"compatible":false,"errors":["python3 not found"],"warnings":[],"host":{"os":"$(uname -s)","arch":"$(uname -m)","python_version":"","agnos_version":""},"bluepilot":{"installed":false,"version":"","branch":"","native_ble":false,"upstream_companion":false,"cereal_available":false,"bt_adapter":false,"bt_enabled_param":""},"addon":{"installed":false,"installed_version":"","candidate_version":"","version_relation":"unknown","service_active":false,"dest":"$DEST","service":"$SERVICE","channel":$CHANNEL,"upstream":"$UPSTREAM","sha256":"","origin":"$CANDIDATE_ORIGIN"}}
EOF
    return 0
  fi

  "$PYTHON" - "$INSPECT_JSON" "$DEST" "$OPENPILOT_DIR" "$PARAMS_DIR" "$BP_BT_STATE_DIR" "$SYSTEMD_DIR" "$SERVICE" "$CHANNEL" "$UPSTREAM" "$CANDIDATE" "$have_candidate" "$CANDIDATE_ORIGIN" "$need_candidate" <<'PY'
from __future__ import annotations
import hashlib, importlib.util, json, os, platform, py_compile, re, socket, subprocess, sys, urllib.request

(
    out_path, dest, op_dir, params_dir, bp_bt_state, systemd_dir, service,
    channel_s, upstream, cand_path, have_cand_s, cand_origin, need_cand_s
) = sys.argv[1:]

channel = int(channel_s)
have_cand = have_cand_s == "1"
need_cand = need_cand_s == "1"

errors: list[str] = []
warnings: list[str] = []

os_name = platform.system()
arch = platform.machine()
py_ver = f"{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}"

agnos_ver = ""
for p in ("/VERSION", "/etc/agnos-version"):
    if os.path.isfile(p):
        try:
            agnos_ver = open(p).read().strip().splitlines()[0]
            break
        except OSError:
            pass

if os_name != "Linux":
    errors.append(f"Unsupported OS '{os_name}': comma RFCOMM bridge requires Linux.")

if sys.version_info < (3, 8):
    errors.append(f"Python {py_ver} is too old; Python >= 3.8 is required.")

# Bluetooth LE L2CAP CoC kernel & Python support
af_bt = hasattr(socket, "AF_BLUETOOTH") and hasattr(socket, "BTPROTO_L2CAP")
l2cap_ok = False
l2cap_err = ""
if af_bt:
    try:
        s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_SEQPACKET, socket.BTPROTO_L2CAP)
        s.close()
        l2cap_ok = True
    except OSError as exc:
        l2cap_err = str(exc)
else:
    l2cap_err = "Python built without AF_BLUETOOTH/BTPROTO_L2CAP"

if not af_bt:
    errors.append(f"BLE L2CAP unsupported in Python ({l2cap_err}).")
elif not l2cap_ok and os.environ.get("BP_ALLOW_NO_BT_SOCKET") != "1":
    low = l2cap_err.lower()
    if "address family not supported" in low or "protocol not supported" in low:
        errors.append(f"Kernel lacks BLE L2CAP support ({l2cap_err}).")
    else:
        warnings.append(f"Could not open test BLE L2CAP socket right now ({l2cap_err}).")

bt_adapter = os.path.isdir("/sys/class/bluetooth/hci0")
bp_bt_enabled = os.path.isfile(os.path.join(bp_bt_state, "enabled"))
bt_param = "1" if bp_bt_enabled else ""
bt_param_path = os.path.join(params_dir, "BluetoothEnabled")
if not bt_param and os.path.isfile(bt_param_path):
    try:
        bt_param = open(bt_param_path).read().strip()
    except OSError:
        pass
if not bt_adapter:
    if not bp_bt_enabled and os.path.isdir(op_dir):
        warnings.append("BluePilot Bluetooth toggle is currently Off (installer will enable it).")
    else:
        warnings.append("No /sys/class/bluetooth/hci0 detected right now; bridge will wait for Bluetooth to come up.")

# BluePilot / openpilot inspection
op_installed = os.path.isdir(op_dir)
op_version = ""
op_branch = ""
native_ble = False
if op_installed:
    vh = os.path.join(op_dir, "common", "version.h")
    if os.path.isfile(vh):
        try:
            m = re.search(r'"([^"]+)"', open(vh).read())
            if m:
                op_version = m.group(1)
        except OSError:
            pass
    try:
        op_branch = subprocess.check_output(
            ["git", "-C", op_dir, "rev-parse", "--abbrev-ref", "HEAD"],
            stderr=subprocess.DEVNULL, text=True, timeout=2
        ).strip()
    except Exception:
        pass
    native_ble = (
        os.path.isdir(os.path.join(op_dir, "bluepilot", "system", "bluetooth"))
        or os.path.isdir(os.path.join(op_dir, "system", "bluetooth"))
    )
    if not native_ble:
        warnings.append("BluePilot 8 native BLE directory not found; RFCOMM bridge still works with companion_server.py or cereal.")
else:
    warnings.append(f"{op_dir} not found (not a standard comma layout).")

cereal_ok = importlib.util.find_spec("cereal") is not None
upstream_ok = False
if upstream:
    try:
        with urllib.request.urlopen(upstream.rstrip("/") + "/state", timeout=0.6) as resp:
            upstream_ok = resp.status == 200
    except Exception:
        upstream_ok = False

if not upstream_ok and not cereal_ok:
    warnings.append("Neither local companion_server.py (8099) nor openpilot cereal is reachable right now.")

# Installed add-on inspection
inst_script = os.path.join(dest, "bp_rfcomm_bridge.py")
inst_ver_file = os.path.join(dest, "VERSION")
addon_installed = os.path.isfile(inst_script)
inst_ver = ""
if addon_installed:
    if os.path.isfile(inst_ver_file):
        try:
            inst_ver = open(inst_ver_file).read().strip().splitlines()[0]
        except OSError:
            pass
    if not inst_ver:
        try:
            inst_ver = subprocess.check_output(
                [sys.executable, inst_script, "--version"],
                stderr=subprocess.DEVNULL, text=True, timeout=2
            ).strip()
        except Exception:
            inst_ver = "0.0.0-legacy"

service_active = False
if os.environ.get("BP_NO_SYSTEMCTL") != "1":
    try:
        r = subprocess.run(["systemctl", "is-active", "--quiet", service], timeout=2)
        service_active = r.returncode == 0
    except Exception:
        pass

# Candidate file validation & compatibility
cand_ver = ""
cand_sha = ""
if need_cand:
    if not have_cand or not os.path.isfile(cand_path):
        errors.append("Failed to locate or download the add-on's files.")
    else:
        cand_sha = hashlib.sha256(open(cand_path, "rb").read()).hexdigest()
        server = os.path.join(os.path.dirname(cand_path), "server")
        for path in [cand_path] + [os.path.join(server, f) for f in sorted(os.listdir(server)) if f.endswith(".py")]:
            try:
                py_compile.compile(path, cfile=os.path.join(os.path.dirname(out_path), "checked.pyc"), doraise=True)
            except py_compile.PyCompileError as exc:
                errors.append(f"Candidate {os.path.basename(path)} failed syntax check: {exc}")
        try:
            cand_ver = subprocess.check_output(
                [sys.executable, cand_path, "--version"],
                stderr=subprocess.DEVNULL, text=True, timeout=3
            ).strip()
            if not re.match(r"^[0-9]+\.[0-9]+\.[0-9]+$", cand_ver):
                errors.append(f"Candidate reported invalid version '{cand_ver}'.")
        except Exception as exc:
            errors.append(f"Candidate bp_rfcomm_bridge.py failed --version check: {exc}")
        try:
            env = dict(os.environ)
            proc = subprocess.run(
                [sys.executable, cand_path, "--self-check", "--upstream", upstream],
                capture_output=True, text=True, timeout=4, env=env
            )
            if proc.returncode != 0 and not errors:
                try:
                    sc = json.loads(proc.stdout.strip() or "{}")
                    if not sc.get("compatible", False):
                        errors.append(f"Bridge self-check failed: {sc.get('rfcomm_error') or 'incompatible'}")
                except Exception:
                    errors.append(f"Bridge self-check failed (exit {proc.returncode}).")
        except Exception as exc:
            errors.append(f"Candidate self-check could not run: {exc}")

# Dest writability check
parent = dest
while parent and not os.path.exists(parent):
    nxt = os.path.dirname(parent)
    if nxt == parent:
        break
    parent = nxt
if need_cand and parent and not os.access(parent, os.W_OK):
    errors.append(f"Destination parent '{parent}' is not writable by user '{os.environ.get('USER', '')}'.")

def parse_ver(v: str) -> tuple[int, int, int] | None:
    m = re.match(r"^([0-9]+)\.([0-9]+)\.([0-9]+)", v or "")
    return (int(m.group(1)), int(m.group(2)), int(m.group(3))) if m else None

relation = "not_installed"
if addon_installed:
    iv, cv = parse_ver(inst_ver), parse_ver(cand_ver)
    if not need_cand or cv is None:
        relation = "installed"
    elif iv is None:
        relation = "upgrade"
    elif cv > iv:
        relation = "upgrade"
    elif cv == iv:
        relation = "up_to_date"
    else:
        relation = "downgrade"
elif need_cand:
    relation = "new_install"

out = {
    "compatible": len(errors) == 0,
    "errors": errors,
    "warnings": warnings,
    "host": {
        "os": os_name,
        "arch": arch,
        "python_version": py_ver,
        "agnos_version": agnos_ver,
    },
    "bluepilot": {
        "installed": op_installed,
        "version": op_version,
        "branch": op_branch,
        "native_ble": native_ble,
        "upstream_companion": upstream_ok,
        "cereal_available": cereal_ok,
        "bt_adapter": bt_adapter,
        "bt_enabled_param": bt_param,
    },
    "addon": {
        "installed": addon_installed,
        "installed_version": inst_ver,
        "candidate_version": cand_ver,
        "version_relation": relation,
        "service_active": service_active,
        "dest": dest,
        "service": service,
        "channel": channel,
        "upstream": upstream,
        "sha256": cand_sha,
        "origin": cand_origin,
    },
}
with open(out_path, "w") as f:
    json.dump(out, f, indent=2)
PY
}

jget() {
  "$PYTHON" -c 'import json,sys; d=json.load(open(sys.argv[1])); cur=d
for k in sys.argv[2].split("."): cur=cur[k]
if isinstance(cur, bool): print("1" if cur else "0")
elif isinstance(cur, list): print("\n".join(str(x) for x in cur))
else: print(cur)' "$INSPECT_JSON" "$1"
}

emit_json_result() {
  local ok_flag="$1" final_action="$2" code="$3"
  "$PYTHON" - "$INSPECT_JSON" "$CHANGES_FILE" "$ok_flag" "$final_action" "$code" "$INSTALLER_VERSION" "$DRY_RUN" "$(hook_state)" "$(server_state)" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
changes = [line.rstrip("\n") for line in open(sys.argv[2]) if line.strip()]
out = {
    "ok": sys.argv[3] == "1",
    "action": sys.argv[4],
    "dry_run": sys.argv[7] == "1",
    "installer_version": sys.argv[6],
    "exit_code": int(sys.argv[5]),
    "compatible": d["compatible"],
    "errors": d["errors"],
    "warnings": d["warnings"],
    "host": d["host"],
    "bluepilot": d["bluepilot"],
    "addon": d["addon"],
    "server": sys.argv[9],
    "aicbm_hook": sys.argv[8],
    "changes": changes,
}
print(json.dumps(out, indent=2))
PY
}

print_summary() {
  local compat bp_inst bp_ver bp_br native_ble upstream_ok cereal_ok bt_ad inst inst_ver cand_ver rel active agnos os_n arch_n py_v
  compat=$(jget compatible)
  os_n=$(jget host.os); arch_n=$(jget host.arch); py_v=$(jget host.python_version); agnos=$(jget host.agnos_version)
  bp_inst=$(jget bluepilot.installed); bp_ver=$(jget bluepilot.version); bp_br=$(jget bluepilot.branch)
  native_ble=$(jget bluepilot.native_ble); upstream_ok=$(jget bluepilot.upstream_companion)
  cereal_ok=$(jget bluepilot.cereal_available); bt_ad=$(jget bluepilot.bt_adapter)
  inst=$(jget addon.installed); inst_ver=$(jget addon.installed_version)
  cand_ver=$(jget addon.candidate_version); rel=$(jget addon.version_relation); active=$(jget addon.service_active)

  say ""
  say "${C_BOLD}BluePilot Companion Screen — Comma Add-on (v${INSTALLER_VERSION})${C_RESET}"
  say "${C_DIM}Installs to ${DEST} and ${SERVER_DEST}; the A-ICBM hook in openpilot asks first.${C_RESET}"
  say ""
  printf '  %-18s %s (%s)%s, Python %s\n' "System:" "$os_n" "$arch_n" "${agnos:+, AGNOS $agnos}" "$py_v"
  if [ "$bp_inst" = "1" ]; then
    printf '  %-18s %s%s (Native BLE: %s)\n' "BluePilot:" "${bp_ver:-detected}" "${bp_br:+ [$bp_br]}" "$([ "$native_ble" = "1" ] && echo yes || echo no)"
  else
    printf '  %-18s %s\n' "BluePilot:" "Not found at $OPENPILOT_DIR"
  fi
  if [ "$upstream_ok" = "1" ]; then
    printf '  %-18s %s\n' "Bridge mode:" "Full bridge (companion_server.py @ $UPSTREAM)"
  elif [ "$cereal_ok" = "1" ]; then
    printf '  %-18s %s\n' "Bridge mode:" "Standalone BluePilot 8 (read-only cereal telemetry)"
  else
    printf '  %-18s %s\n' "Bridge mode:" "Standby (auto-detects companion_server.py or cereal at runtime)"
  fi
  printf '  %-18s %s (RFCOMM ch %s)\n' "Bluetooth:" "$([ "$bt_ad" = "1" ] && echo "hci0 present" || echo "hci0 not up yet")" "$CHANNEL"
  if [ "$inst" = "1" ]; then
    printf '  %-18s v%s (%s)\n' "Installed add-on:" "${inst_ver:-unknown}" "$([ "$active" = "1" ] && echo "service active" || echo "service stopped")"
  else
    printf '  %-18s Not installed\n' "Installed add-on:"
  fi
  printf '  %-18s %s\n' "Our server:" "$(server_state)"
  printf '  %-18s %s\n' "A-ICBM hook:" "$(hook_says)"
  if [ -n "$cand_ver" ]; then
    printf '  %-18s v%s (%s)\n' "Package version:" "$cand_ver" "$rel"
  fi
  if [ "$compat" = "1" ]; then
    printf '  %-18s %sCOMPATIBLE%s\n' "Compatibility:" "$C_GREEN$C_BOLD" "$C_RESET"
  else
    printf '  %-18s %sINCOMPATIBLE%s\n' "Compatibility:" "$C_RED$C_BOLD" "$C_RESET"
  fi

  local errs warns line
  errs=$(jget errors)
  if [ -n "$errs" ]; then
    say ""
    while IFS= read -r line; do [ -n "$line" ] && err_msg "$line"; done <<< "$errs"
  fi
  warns=$(jget warnings)
  if [ -n "$warns" ]; then
    say ""
    while IFS= read -r line; do [ -n "$line" ] && warn_msg "$line"; done <<< "$warns"
  fi
}

prompt_line() {
  local prompt="$1" ans=""
  if [ -t 0 ]; then
    read -r -p "$prompt" ans || true
  elif [ -r /dev/tty ]; then
    read -r -p "$prompt" ans < /dev/tty || true
  fi
  printf '%s' "$ans"
}

remount_root_rw_if_needed() {
  [ "$DRY_RUN" -eq 1 ] && return 0
  [ "${BP_NO_SYSTEMCTL:-0}" = "1" ] && return 0
  if [ -d "$SYSTEMD_DIR" ] && [ ! -w "$SYSTEMD_DIR" ]; then
    if command -v findmnt >/dev/null 2>&1 && findmnt -no OPTIONS -T "$SYSTEMD_DIR" 2>/dev/null | grep -qw ro; then
      sudo mount -o remount,rw /
      REMOUNTED_RO=1
    fi
  fi
}

has_systemctl() { [ "${BP_NO_SYSTEMCTL:-0}" != "1" ] && command -v systemctl >/dev/null 2>&1; }
service_runs() { has_systemctl && systemctl is-active --quiet "$1"; }
wants_link() { printf '%s' "$SYSTEMD_DIR/multi-user.target.wants/$1"; }

server_state() {
  if [ ! -f "$SERVER_DEST/companion_server.py" ]; then echo "not installed"
  elif service_runs "$SERVER_SERVICE"; then echo "running"
  elif [ -f "$SYSTEMD_DIR/$SERVER_SERVICE" ]; then echo "stopped"
  else echo "there, but not managed by this script yet"
  fi
}

# --- The A-ICBM hook: aicbm_link.patch in BluePilot's own files ---

# none: no A-ICBM this can hook into. in: it is there. fits: it can go in. unfit: this A-ICBM is another version.
hook_state() {
  if [ ! -f "$OPENPILOT_DIR/bluepilot/aicbm/scheduler.py" ]; then echo none
  elif grep -q "^COMPANION_LINK" "$OPENPILOT_DIR/$AICBM_DAEMON"; then echo in
  elif [ ! -f "$PKG/server/aicbm_link.patch" ]; then echo out
  elif (cd "$OPENPILOT_DIR" && git apply --check "$PKG/server/aicbm_link.patch") 2>/dev/null; then echo fits
  else echo unfit
  fi
}
hook_says() {
  case "$(hook_state)" in
    in) echo "in" ;;
    none) echo "this BluePilot has no A-ICBM (8.0 layout)" ;;
    unfit) echo "doesn't fit this A-ICBM version; the rest works without it" ;;
    *) echo "not in yet" ;;
  esac
}

aicbm_loads() {
  if [ -n "${BP_AICBM_LOADS:-}" ]; then "$BP_AICBM_LOADS"; return; fi
  (cd "$OPENPILOT_DIR" && PYTHONPATH="$OPENPILOT_DIR:$OPENPILOT_DIR/openpilot" PYTHONDONTWRITEBYTECODE=1 "$PYTHON" -c "import bluepilot.aicbm.aicbm_daemon, bluepilot.aicbm.availability") >/dev/null 2>&1
}

hook_in() {
  if ! aicbm_loads; then
    warn_msg "A-ICBM can't be loaded yet, so the hook is left out. A fresh BluePilot first has to finish building: run this again then."
    add_change "A-ICBM hook left out: A-ICBM does not load yet"
    return 1
  fi
  (cd "$OPENPILOT_DIR" && git apply "$PKG/server/aicbm_link.patch") || return 1
  if ! aicbm_loads; then
    (cd "$OPENPILOT_DIR" && git apply -R "$PKG/server/aicbm_link.patch")
    warn_msg "A-ICBM does not load with the hook. It is out again, and A-ICBM is as it was."
    add_change "A-ICBM hook taken out again: A-ICBM does not load with it"
    return 1
  fi
  add_change "Added the A-ICBM hook to $OPENPILOT_DIR/bluepilot/aicbm"
}

hook_out() {
  [ "$(hook_state)" = in ] || return 0
  if [ -f "$PKG/server/aicbm_link.patch" ] && (cd "$OPENPILOT_DIR" && git apply -R "$PKG/server/aicbm_link.patch") 2>/dev/null; then
    add_change "Took the A-ICBM hook out of $OPENPILOT_DIR/bluepilot/aicbm"
  else
    warn_msg "The A-ICBM hook could not be taken out cleanly. It does nothing once our files are gone, and the next BluePilot update removes it."
    add_change "A-ICBM hook left in; it does nothing without $SERVER_DEST/aicbm_link.py"
  fi
}

# A-ICBM that already runs starts again with the new files; BluePilot itself restarts it.
aicbm_again() {
  has_systemctl || return 0
  local pid
  pid=$(pgrep -f "^bluepilot\.aicbm\.aicbm_daemon" | head -1 || true)
  [ -z "$pid" ] || kill -INT "$pid" 2>/dev/null || true
}

refuse_while_driving() {
  if [ "$(cat "$PARAMS_DIR/IsOffroad" 2>/dev/null || true)" = 0 ]; then
    [ "$JSON_OUT" -eq 1 ] && { add_change "The truck is on; nothing was changed"; emit_json_result 0 "$1" 1; }
    err_msg "The truck is on. Turn it off and try again; nothing was changed."
    exit 1
  fi
}

# --- Our server ---

# The screen's buttons need a PIN. One from before is kept, also from where it was kept before this script.
make_pin() {
  local pin="$SERVER_DEST/control.pin" old typed=""
  [ -s "$pin" ] && return 0
  for old in "$DATA_DIR/hs2_icbm_dash.pin" "$DATA_DIR/acbm_dash.pin"; do
    if [ -s "$old" ]; then
      (umask 077 && cat "$old" > "$pin") && rm -f "$old"
      add_change "Kept your control PIN ($pin)"
      return 0
    fi
  done
  while [ "$AUTO_YES" -eq 0 ]; do
    typed=$(prompt_line "Choose a PIN for the screen's buttons, 4 to 8 digits (Enter picks one for you): ")
    [ -z "$typed" ] && break
    printf '%s' "$typed" | grep -qE '^[0-9]{4,8}$' && break
    warn_msg "Only digits, 4 to 8 of them."
  done
  [ -n "$typed" ] || typed=$("$PYTHON" -c 'import secrets; print(f"{secrets.randbelow(10000):04d}")')
  (umask 077 && printf '%s\n' "$typed" > "$pin")
  NEW_PIN="$typed"
  add_change "New control PIN: $typed"
}

# Before this script had the server, it was started from continue.sh in tmux.
retire_old_start() {
  local hook="$DATA_DIR/continue.sh" flags="$DATA_DIR/aicbm.extra_flags" f
  if [ -f "$hook" ] && grep -q companion_autostart.sh "$hook"; then
    grep -v companion_autostart.sh "$hook" > "$hook.new" || true
    chmod --reference="$hook" "$hook.new" 2>/dev/null || chmod 755 "$hook.new"
    mv "$hook.new" "$hook"
    add_change "Took the old start of our server out of $hook"
  fi
  if [ -f "$SERVER_DEST/companion_autostart.sh" ]; then
    command -v tmux >/dev/null 2>&1 && tmux kill-session -t =companion 2>/dev/null || true
    rm -f "$SERVER_DEST/companion_autostart.sh" "$SERVER_DEST/server.log"
    add_change "Removed the old $SERVER_DEST/companion_autostart.sh"
  fi
  if [ -f "$flags" ] && [ -f "$OPENPILOT_DIR/bluepilot/aicbm/scheduler.py" ]; then  # only A-ICBM before 8.0 read it
    sed -E -e 's/--(live-state|control)([[:space:]]+|=)[^[:space:]]+//g' -e '/^[[:space:]]*$/d' "$flags" > "$flags.new"
    if [ -s "$flags.new" ]; then mv "$flags.new" "$flags"; else rm -f "$flags" "$flags.new"; fi
  fi
}

bridge_unit() {
  cat <<EOF
[Unit]
Description=BluePilot Companion Screen Bluetooth RFCOMM Bridge
After=bluetooth.service btattach.service network.target

[Service]
Type=simple
User=${BP_SERVICE_USER:-comma}
Environment=PYTHONDONTWRITEBYTECODE=1
ExecStartPre=-+$PYTHON $DEST/bp_rfcomm_bridge.py --write-keys
ExecStart=$PYTHON -u $DEST/bp_rfcomm_bridge.py --psm $CHANNEL --upstream $UPSTREAM
Restart=always
RestartSec=3
MemoryMax=160M

[Install]
WantedBy=multi-user.target
EOF
}

server_unit() {
  cat <<EOF
[Unit]
Description=BluePilot Companion Screen server (A-ICBM, gauges, map, settings)

[Service]
Type=simple
User=${BP_SERVICE_USER:-comma}
Environment=PYTHONDONTWRITEBYTECODE=1
ExecStart=$PYTHON -u $SERVER_DEST/companion_server.py
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF
}

# Everything there, the same, and running
nothing_to_do() {
  local f
  [ "$(jget addon.version_relation)" = up_to_date ] || return 1
  cmp -s "$CANDIDATE" "$DEST/bp_rfcomm_bridge.py" || return 1
  for f in $SERVER_FILES; do cmp -s "$PKG/server/$f" "$SERVER_DEST/$f" || return 1; done
  [ -s "$SERVER_DEST/control.pin" ] || return 1
  if has_systemctl || [ -n "${BP_SYSTEMD_DIR:-}" ]; then
    [ "$(cat "$SYSTEMD_DIR/$SERVICE" 2>/dev/null)" = "$(bridge_unit)" ] || return 1
    [ "$(cat "$SYSTEMD_DIR/$SERVER_SERVICE" 2>/dev/null)" = "$(server_unit)" ] || return 1
  fi
  ! has_systemctl || { service_runs "$SERVICE" && service_runs "$SERVER_SERVICE"; }
}

do_uninstall() {
  local one f left=0
  for one in "$SERVICE" "$SERVER_SERVICE"; do
    if [ -f "$SYSTEMD_DIR/$one" ] || [ -L "$(wants_link "$one")" ] || service_runs "$one"; then left=1; fi
  done
  for f in $SERVER_FILES; do [ ! -e "$SERVER_DEST/$f" ] || left=1; done
  if [ "$PURGE" -eq 1 ]; then for f in $SERVER_KEPT; do [ ! -e "$SERVER_DEST/$f" ] || left=1; done; fi
  if [ "$left" -eq 0 ] && [ ! -d "$DEST" ] && [ "$(hook_state)" != in ]; then
    add_change "Nothing to remove (add-on not installed)"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "noop" 0
    else
      ok_msg "Not installed. Nothing to remove."
    fi
    return 0
  fi

  if [ "$DRY_RUN" -eq 1 ]; then
    add_change "Would stop and remove $SERVICE and $SERVER_SERVICE"
    add_change "Would remove $DEST and our files in $SERVER_DEST"
    [ "$(hook_state)" != in ] || add_change "Would take the A-ICBM hook out"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "dry_run" 0
    else
      while IFS= read -r one; do info "[dry-run] $one"; done < "$CHANGES_FILE"
    fi
    return 0
  fi

  refuse_while_driving uninstall
  if has_systemctl; then
    # First of all: on the comma / is read-only, and there "disable --now" fails before it stops anything.
    remount_root_rw_if_needed
    for one in "$SERVICE" "$SERVER_SERVICE"; do
      sudo systemctl stop "$one" 2>/dev/null || true
      if service_runs "$one"; then
        add_change "$one does not stop; nothing was removed"
        [ "$JSON_OUT" -eq 1 ] && emit_json_result 0 "uninstall" 1
        err_msg "$one does not stop. Nothing was removed."
        exit 1
      fi
    done
    for one in "$SERVICE" "$SERVER_SERVICE"; do
      sudo systemctl disable "$one" >/dev/null 2>&1 || true
      sudo rm -f "$SYSTEMD_DIR/$one" "$(wants_link "$one")"
    done
    add_change "Stopped and removed $SERVICE and $SERVER_SERVICE"
    sudo systemctl daemon-reload 2>/dev/null || true
  else
    for one in "$SERVICE" "$SERVER_SERVICE"; do rm -f "$SYSTEMD_DIR/$one" "$(wants_link "$one")"; done
  fi

  retire_old_start
  hook_out
  if [ -d "$DEST" ]; then
    rm -rf "$DEST"
    add_change "Removed $DEST"
  fi
  if [ -d "$SERVER_DEST" ]; then
    for f in $SERVER_FILES; do rm -f "$SERVER_DEST/$f"; done
    [ "$PURGE" -eq 0 ] || for f in $SERVER_KEPT; do rm -f "$SERVER_DEST/$f"; done
    rm -rf "$SERVER_DEST/__pycache__"
    rmdir "$SERVER_DEST" 2>/dev/null || true
    add_change "Removed our files from $SERVER_DEST"
  fi
  aicbm_again

  # Refresh state for JSON
  run_inspect 0
  if [ "$JSON_OUT" -eq 1 ]; then
    emit_json_result 1 "uninstall" 0
  else
    ok_msg "Removed the screen's Bluetooth link and our server."
    while IFS= read -r one; do info "$one"; done < "$CHANGES_FILE"
    if [ -d "$SERVER_DEST" ]; then info "Kept in $SERVER_DEST: $(ls -A "$SERVER_DEST" | tr '\n' ' ')"; fi
    info "The pairing and BluePilot's own Bluetooth are unaffected."
  fi
}

hook_note() {
  case "$(hook_state)" in
    fits|out) warn_msg "The A-ICBM hook isn't in, so the screen doesn't show A-ICBM. To add it, run this again with --aicbm-hook." ;;
    unfit) warn_msg "The A-ICBM hook doesn't fit this version of A-ICBM, so the screen doesn't show A-ICBM. Everything else works." ;;
  esac
}

do_install() {
  local compat rel cand_ver inst_ver final_action hook want_hook=0 ans f one
  NEW_PIN=""
  compat=$(jget compatible)
  rel=$(jget addon.version_relation)
  cand_ver=$(jget addon.candidate_version)
  inst_ver=$(jget addon.installed_version)

  if [ "$compat" != "1" ]; then
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 0 "install" 3
    else
      err_msg "Refusing to install: compatibility check failed."
    fi
    exit 3
  fi

  hook=$(hook_state)
  if [ "$hook" = fits ] && [ "$DRY_RUN" -eq 0 ]; then
    if [ "$ADD_HOOK" -eq 1 ]; then
      want_hook=1
    elif [ "$AUTO_YES" -eq 0 ]; then
      say ""
      say "A-ICBM can't be seen or set from the screen without our hook: a few lines in two of BluePilot's own"
      say "files. They do nothing once this is uninstalled, and a BluePilot update takes them out."
      ans=$(prompt_line "Add the A-ICBM hook? [Y/n] ")
      case "$ans" in n|N|no|NO) ;; *) want_hook=1 ;; esac
    fi
  fi
  if [ "$want_hook" -eq 1 ] && [ "$(cat "$PARAMS_DIR/IsOffroad" 2>/dev/null || true)" != 1 ]; then
    want_hook=0
    warn_msg "The hook only goes in while the truck is known to be off. Run this again then."
  fi

  if [ "$FORCE" -eq 0 ] && [ "$want_hook" -eq 0 ] && nothing_to_do; then
    add_change "Already at v$inst_ver (pass --force to reinstall)"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "noop" 0
    else
      ok_msg "Already up to date (v$inst_ver). Pass --force to reinstall."
      hook_note
    fi
    return 0
  fi

  final_action="install"
  [ "$rel" = "upgrade" ] && final_action="upgrade"
  [ "$rel" = "up_to_date" ] && final_action="reinstall"

  if [ "$DRY_RUN" -eq 1 ]; then
    add_change "Would write $DEST/bp_rfcomm_bridge.py (v$cand_ver)"
    add_change "Would write our server to $SERVER_DEST"
    [ "$hook" != fits ] || add_change "Would offer the A-ICBM hook (two files in $OPENPILOT_DIR/bluepilot/aicbm)"
    if [ "$(jget bluepilot.native_ble)" = "1" ]; then
      [ -f "$BP_BT_STATE_DIR/enabled" ] || add_change "Would enable BluePilot Bluetooth ($BP_BT_STATE_DIR/enabled)"
      [ "$(cat "$BP_BT_STATE_DIR/live-preview" 2>/dev/null || true)" = "1" ] || add_change "Would enable BluePilot Live view ($BP_BT_STATE_DIR/live-preview)"
    elif [ -d "$PARAMS_DIR" ] && [ "$(cat "$PARAMS_DIR/BluetoothEnabled" 2>/dev/null || true)" != "1" ]; then
      add_change "Would set $PARAMS_DIR/BluetoothEnabled=1"
    fi
    add_change "Would install and start $SERVICE and $SERVER_SERVICE"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "dry_run" 0
    else
      while IFS= read -r one; do info "[dry-run] $one"; done < "$CHANGES_FILE"
    fi
    return 0
  fi

  refuse_while_driving install
  mkdir -p "$DEST" "$SERVER_DEST"
  for f in $SERVER_FILES; do
    cp "$PKG/server/$f" "$SERVER_DEST/$f.new"
    mv "$SERVER_DEST/$f.new" "$SERVER_DEST/$f"
  done
  add_change "Installed our server in $SERVER_DEST"
  make_pin
  retire_old_start
  [ "$want_hook" -eq 0 ] || hook_in || true
  cp "$CANDIDATE" "$DEST/bp_rfcomm_bridge.py.new"
  chmod +x "$DEST/bp_rfcomm_bridge.py.new"
  mv "$DEST/bp_rfcomm_bridge.py.new" "$DEST/bp_rfcomm_bridge.py"
  printf '%s\n' "$cand_ver" > "$DEST/VERSION.new"
  mv "$DEST/VERSION.new" "$DEST/VERSION"
  add_change "Installed $DEST/bp_rfcomm_bridge.py (v$cand_ver)"

  # Enable Bluetooth through BluePilot 8's own switch (/data/bluepilot-bluetooth) when present;
  # BluePilot manages btattach + bluetoothd itself and ignores AGNOS's BluetoothEnabled param.
  if [ "$(jget bluepilot.native_ble)" = "1" ]; then
    mkdir -p "$BP_BT_STATE_DIR"
    if [ ! -f "$BP_BT_STATE_DIR/enabled" ]; then
      printf '1' > "$BP_BT_STATE_DIR/enabled.tmp" && mv "$BP_BT_STATE_DIR/enabled.tmp" "$BP_BT_STATE_DIR/enabled"
      rm -f "$BP_BT_STATE_DIR/error"
      add_change "Enabled BluePilot Bluetooth ($BP_BT_STATE_DIR/enabled)"
    fi
    if [ "$(cat "$BP_BT_STATE_DIR/live-preview" 2>/dev/null || true)" != "1" ]; then
      printf '1' > "$BP_BT_STATE_DIR/live-preview.tmp" && mv "$BP_BT_STATE_DIR/live-preview.tmp" "$BP_BT_STATE_DIR/live-preview"
      add_change "Enabled BluePilot Live view ($BP_BT_STATE_DIR/live-preview)"
    fi
  elif [ -d "$PARAMS_DIR" ] && [ "$(cat "$PARAMS_DIR/BluetoothEnabled" 2>/dev/null || true)" != "1" ]; then
    printf '1' > "$PARAMS_DIR/BluetoothEnabled"
    add_change "Enabled $PARAMS_DIR/BluetoothEnabled=1"
  fi

  if has_systemctl && sudo -n true 2>/dev/null; then
    remount_root_rw_if_needed
    bridge_unit | sudo tee "$SYSTEMD_DIR/$SERVICE" >/dev/null
    server_unit | sudo tee "$SYSTEMD_DIR/$SERVER_SERVICE" >/dev/null
    sudo systemctl daemon-reload
    for one in "$SERVER_SERVICE" "$SERVICE"; do
      sudo systemctl enable "$one" >/dev/null 2>&1 || true
      sudo systemctl restart "$one"
    done
    add_change "Installed and started $SERVICE and $SERVER_SERVICE"
    aicbm_again
  elif [ -n "${BP_SYSTEMD_DIR:-}" ]; then
    mkdir -p "$SYSTEMD_DIR"
    bridge_unit > "$SYSTEMD_DIR/$SERVICE"
    server_unit > "$SYSTEMD_DIR/$SERVER_SERVICE"
    add_change "Wrote the two units to $SYSTEMD_DIR (systemctl skipped)"
  else
    add_change "Installed the files only: no systemd or sudo here"
  fi

  run_inspect 1
  if [ "$JSON_OUT" -eq 1 ]; then
    emit_json_result 1 "$final_action" 0
  else
    ok_msg "Installed v$cand_ver ($final_action)."
    while IFS= read -r one; do info "$one"; done < "$CHANGES_FILE"
    for one in "$SERVICE" "$SERVER_SERVICE"; do
      ! has_systemctl || service_runs "$one" || err_msg "$one is not running: sudo journalctl -u $one"
    done
    hook_note
    say ""
    if [ -n "$NEW_PIN" ]; then say "${C_BOLD}Control PIN: $NEW_PIN${C_RESET}   Type it on the screen once: menu, Setup, Control PIN."; fi
    if ! ls "$BP_BT_STATE_DIR"/bond-*.json >/dev/null 2>&1; then
      say "Next: pair the screen. On the comma: BluePilot Settings > Companion > Pair, then type the 6 digits on the screen."
    fi
    if [ "$want_hook" -eq 1 ] && [ "$(hook_state)" = in ]; then say "Next: restart the comma once, so that BluePilot picks up the hook."; fi
    [ -d "$DATA_DIR/media/0/osm/offline" ] || say "For road names and streets, download a map in the comma's own settings (OSM)."
  fi
}

# ===== Main flow =====
if [ "$ACTION" = "uninstall" ]; then
  run_inspect 0
  fetch_candidate || true  # the patch, to take the hook out with
  [ "$JSON_OUT" -eq 0 ] && print_summary
  if [ "$AUTO_YES" -eq 0 ] && [ "$DRY_RUN" -eq 0 ]; then
    say ""
    ans=$(prompt_line "Remove everything of the screen from this comma? [y/N] ")
    case "$ans" in
      y|Y|yes|YES) ;;
      *) say "Cancelled."; exit 0 ;;
    esac
  fi
  do_uninstall
  exit 0
fi

if [ "$ACTION" = "check" ]; then
  run_inspect 1
  compat=$(jget compatible)
  code=0
  [ "$compat" = "1" ] || code=3
  if [ "$JSON_OUT" -eq 1 ]; then
    emit_json_result "$compat" "check" "$code"
  else
    print_summary
  fi
  exit "$code"
fi

if [ "$ACTION" = "install" ]; then
  run_inspect 1
  [ "$JSON_OUT" -eq 0 ] && print_summary
  if [ "$AUTO_YES" -eq 0 ] && [ "$DRY_RUN" -eq 0 ] && [ "$(jget compatible)" = "1" ]; then
    say ""
    ans=$(prompt_line "Install to $DEST and $SERVER_DEST? [Y/n] ")
    case "$ans" in
      n|N|no|NO) say "Cancelled."; exit 0 ;;
    esac
  fi
  do_install
  exit 0
fi

# Interactive menu mode (no explicit action flag and not --headless)
run_inspect 1
print_summary

if [ ! -t 0 ] && [ ! -r /dev/tty ]; then
  err_msg "No interactive terminal available. Pass --headless --install, --check, or --uninstall."
  exit 2
fi

inst=$(jget addon.installed)
rel=$(jget addon.version_relation)
cand_ver=$(jget addon.candidate_version)
compat=$(jget compatible)

say ""
say "${C_BOLD}What would you like to do?${C_RESET}"
if [ "$compat" = "1" ]; then
  case "$rel" in
    upgrade)     say "  1) Upgrade add-on to v$cand_ver" ;;
    up_to_date)  say "  1) Reinstall add-on v$cand_ver" ;;
    *)           say "  1) Install add-on v$cand_ver (to $DEST)" ;;
  esac
else
  say "  1) ${C_DIM}Install unavailable (incompatible environment)${C_RESET}"
fi
if [ "$inst" = "1" ]; then
  say "  2) Uninstall add-on"
  say "  3) Dry-run (preview install changes)"
  say "  4) Exit"
else
  say "  2) Dry-run (preview install changes)"
  say "  3) Exit"
fi
say ""

choice=$(prompt_line "Choose an option: ")
case "$choice" in
  1)
    [ "$rel" = "up_to_date" ] && FORCE=1
    do_install ;;
  2)
    if [ "$inst" = "1" ]; then
      ans=$(prompt_line "Remove everything of the screen from this comma? [y/N] ")
      case "$ans" in
        y|Y|yes|YES) do_uninstall ;;
        *) say "Cancelled." ;;
      esac
    else
      DRY_RUN=1
      do_install
    fi ;;
  3)
    if [ "$inst" = "1" ]; then
      DRY_RUN=1
      do_install
    else
      say "Exited without changes."
    fi ;;
  *)
    say "Exited without changes." ;;
esac
