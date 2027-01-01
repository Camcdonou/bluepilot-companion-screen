#!/usr/bin/env bash
# BluePilot Companion Screen — Optional Tier 2 Comma Add-on Installer
#
# Installs the Bluetooth RFCOMM bridge completely outside /data/openpilot
# (under /data/companion-bt) so it survives BluePilot updates and never
# dirties your openpilot git tree.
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

INSTALLER_VERSION="0.6.1"
DEST="${BP_DEST:-/data/companion-bt}"
OPENPILOT_DIR="${BP_OPENPILOT:-/data/openpilot}"
PARAMS_DIR="${BP_PARAMS:-/data/params/d}"
BP_BT_STATE_DIR="${BP_BT_STATE_DIR:-/data/bluepilot-bluetooth}"
SYSTEMD_DIR="${BP_SYSTEMD_DIR:-/etc/systemd/system}"
SERVICE="bp-companion-rfcomm.service"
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
REMOUNTED_RO=0

usage() {
  cat <<'EOF'
BluePilot Companion Screen — Comma Add-on Installer

Usage:
  install.sh [OPTIONS]

Actions (default: interactive wizard on TTY, or --install with --headless):
  --check, --status       Check installed version & compatibility (read-only)
  --install               Install or upgrade the RFCOMM bridge add-on
  --uninstall, --remove   Stop service and remove the add-on cleanly

Headless & AI-agent options:
  --headless              Non-interactive mode (no prompts, no color; implies --yes for explicit actions)
  -y, --yes               Skip confirmation prompts
  --dry-run               Preview compatibility & planned changes without modifying files
  --json                  Emit a single machine-readable JSON object to stdout
  --force                 Reinstall even if the same version is already installed
  --no-color              Disable ANSI terminal colors

Configuration options:
  --ref <branch|tag>      GitHub ref to fetch from when run standalone (default: dev)
  --source <dir>          Use local directory containing bp_rfcomm_bridge.py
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
REPO_RAW="${BP_COMPANION_RAW:-https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/$REPO_REF}"
CANDIDATE="$TMPDIR_WORK/bp_rfcomm_bridge.py"
CANDIDATE_ORIGIN=""

fetch_candidate() {
  if [ -n "$SOURCE_DIR" ]; then
    if [ ! -f "$SOURCE_DIR/bp_rfcomm_bridge.py" ]; then
      return 1
    fi
    cp "$SOURCE_DIR/bp_rfcomm_bridge.py" "$CANDIDATE"
    CANDIDATE_ORIGIN="$SOURCE_DIR/bp_rfcomm_bridge.py"
    return 0
  fi
  if [ -n "$SCRIPT_DIR" ] && [ -f "$SCRIPT_DIR/bp_rfcomm_bridge.py" ]; then
    cp "$SCRIPT_DIR/bp_rfcomm_bridge.py" "$CANDIDATE"
    CANDIDATE_ORIGIN="$SCRIPT_DIR/bp_rfcomm_bridge.py"
    return 0
  fi
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL "$REPO_RAW/comma/bp_rfcomm_bridge.py" -o "$CANDIDATE" || return 1
    CANDIDATE_ORIGIN="$REPO_RAW/comma/bp_rfcomm_bridge.py"
    return 0
  fi
  return 1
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
        errors.append("Failed to locate or download bp_rfcomm_bridge.py.")
    else:
        cand_sha = hashlib.sha256(open(cand_path, "rb").read()).hexdigest()
        try:
            py_compile.compile(cand_path, doraise=True)
        except py_compile.PyCompileError as exc:
            errors.append(f"Candidate bp_rfcomm_bridge.py failed syntax check: {exc}")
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
  "$PYTHON" - "$INSPECT_JSON" "$CHANGES_FILE" "$ok_flag" "$final_action" "$code" "$INSTALLER_VERSION" "$DRY_RUN" <<'PY'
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
  say "${C_DIM}Installs outside /data/openpilot (under ${DEST}); never modifies openpilot.${C_RESET}"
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

service_runs() {
  [ "${BP_NO_SYSTEMCTL:-0}" != "1" ] && command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet "$SERVICE"
}

do_uninstall() {
  local inst link
  inst=$(jget addon.installed)
  link="$SYSTEMD_DIR/multi-user.target.wants/$SERVICE"
  if [ "$inst" != "1" ] && [ ! -f "$SYSTEMD_DIR/$SERVICE" ] && [ ! -L "$link" ] && [ ! -d "$DEST" ] && ! service_runs; then
    add_change "Nothing to remove (add-on not installed)"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "noop" 0
    else
      ok_msg "BluePilot Companion RFCOMM add-on is not installed. Nothing to remove."
    fi
    return 0
  fi

  if [ "$DRY_RUN" -eq 1 ]; then
    add_change "Would disable and stop $SERVICE"
    add_change "Would remove $SYSTEMD_DIR/$SERVICE"
    add_change "Would remove $DEST"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "dry_run" 0
    else
      info "[dry-run] Would stop and disable $SERVICE, remove $SYSTEMD_DIR/$SERVICE, and remove $DEST."
      info "[dry-run] /data/openpilot and native BluePilot 8 BLE are untouched."
    fi
    return 0
  fi

  if [ "${BP_NO_SYSTEMCTL:-0}" != "1" ] && command -v systemctl >/dev/null 2>&1; then
    # First of all: on the comma / is read-only, and there "disable --now" fails before it stops anything.
    remount_root_rw_if_needed
    sudo systemctl stop "$SERVICE" 2>/dev/null || true
    if service_runs; then
      add_change "$SERVICE does not stop; nothing was removed"
      [ "$JSON_OUT" -eq 1 ] && emit_json_result 0 "uninstall" 1
      err_msg "$SERVICE does not stop. Nothing was removed."
      exit 1
    fi
    sudo systemctl disable "$SERVICE" >/dev/null 2>&1 || true
    sudo rm -f "$SYSTEMD_DIR/$SERVICE" "$link"
    add_change "Stopped and removed $SERVICE"
    sudo systemctl daemon-reload 2>/dev/null || true
  elif [ -f "$SYSTEMD_DIR/$SERVICE" ]; then
    rm -f "$SYSTEMD_DIR/$SERVICE"
    add_change "Removed $SYSTEMD_DIR/$SERVICE"
  fi

  if [ -d "$DEST" ]; then
    rm -rf "$DEST"
    add_change "Removed $DEST"
  fi

  # Refresh state for JSON
  run_inspect 0
  if [ "$JSON_OUT" -eq 1 ]; then
    emit_json_result 1 "uninstall" 0
  else
    ok_msg "Removed BluePilot Companion RFCOMM add-on."
    info "/data/openpilot and native BluePilot 8 BLE are unaffected."
  fi
}

do_install() {
  local compat rel cand_ver inst_ver final_action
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

  if [ "$rel" = "up_to_date" ] && [ "$FORCE" -eq 0 ]; then
    add_change "Already at v$inst_ver (pass --force to reinstall)"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "noop" 0
    else
      ok_msg "Already up to date (v$inst_ver). Pass --force to reinstall."
    fi
    return 0
  fi

  final_action="install"
  [ "$rel" = "upgrade" ] && final_action="upgrade"
  [ "$rel" = "up_to_date" ] && final_action="reinstall"

  if [ "$DRY_RUN" -eq 1 ]; then
    add_change "Would write $DEST/bp_rfcomm_bridge.py (v$cand_ver)"
    add_change "Would write $DEST/VERSION ($cand_ver)"
    if [ "$(jget bluepilot.native_ble)" = "1" ]; then
      [ -f "$BP_BT_STATE_DIR/enabled" ] || add_change "Would enable BluePilot Bluetooth ($BP_BT_STATE_DIR/enabled)"
      [ "$(cat "$BP_BT_STATE_DIR/live-preview" 2>/dev/null || true)" = "1" ] || add_change "Would enable BluePilot Live view ($BP_BT_STATE_DIR/live-preview)"
    elif [ -d "$PARAMS_DIR" ] && [ "$(cat "$PARAMS_DIR/BluetoothEnabled" 2>/dev/null || true)" != "1" ]; then
      add_change "Would set $PARAMS_DIR/BluetoothEnabled=1"
    fi
    add_change "Would install and enable $SYSTEMD_DIR/$SERVICE (RFCOMM ch $CHANNEL)"
    if [ "$JSON_OUT" -eq 1 ]; then
      emit_json_result 1 "dry_run" 0
    else
      info "[dry-run] Would $final_action v$cand_ver to $DEST and configure $SERVICE (ch $CHANNEL)."
      info "[dry-run] /data/openpilot will not be modified."
    fi
    return 0
  fi

  mkdir -p "$DEST"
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

  local unit_content
  unit_content="[Unit]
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
"

  if [ "${BP_NO_SYSTEMCTL:-0}" != "1" ] && command -v systemctl >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
    remount_root_rw_if_needed
    printf '%s' "$unit_content" | sudo tee "$SYSTEMD_DIR/$SERVICE" >/dev/null
    sudo systemctl daemon-reload
    sudo systemctl enable "$SERVICE" >/dev/null 2>&1 || true
    sudo systemctl restart "$SERVICE"
    add_change "Installed and started systemd unit $SERVICE"
  elif [ -n "${BP_SYSTEMD_DIR:-}" ]; then
    mkdir -p "$SYSTEMD_DIR"
    printf '%s' "$unit_content" > "$SYSTEMD_DIR/$SERVICE"
    add_change "Wrote systemd unit $SYSTEMD_DIR/$SERVICE (systemctl skipped)"
  else
    add_change "Installed binary only (systemd/sudo unavailable; run: $PYTHON $DEST/bp_rfcomm_bridge.py --channel $CHANNEL)"
  fi

  run_inspect 1
  if [ "$JSON_OUT" -eq 1 ]; then
    emit_json_result 1 "$final_action" 0
  else
    ok_msg "Installed BluePilot Companion RFCOMM add-on v$cand_ver ($final_action)."
    if [ "$(jget addon.service_active)" = "1" ]; then
      ok_msg "Service $SERVICE is active."
    fi
    say ""
    say "Next: Pair your Pi screen via BluePilot Settings > Companion > Pair (6-digit code)."
    say "The Pi automatically upgrades to RFCOMM ch $CHANNEL for map, controls, and full gauges."
  fi
}

# ===== Main flow =====
if [ "$ACTION" = "uninstall" ]; then
  run_inspect 0
  [ "$JSON_OUT" -eq 0 ] && print_summary
  if [ "$AUTO_YES" -eq 0 ] && [ "$DRY_RUN" -eq 0 ]; then
    say ""
    ans=$(prompt_line "Uninstall BluePilot Companion RFCOMM add-on from $DEST? [y/N] ")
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
    ans=$(prompt_line "Proceed with installation to $DEST? [Y/n] ")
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
      ans=$(prompt_line "Confirm uninstall from $DEST? [y/N] ")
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
