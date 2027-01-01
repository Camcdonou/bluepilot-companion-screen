#!/usr/bin/env bash
# Optional Tier 2 installer for the BluePilot Companion Screen Bluetooth RFCOMM bridge.
# Installs completely outside /data/openpilot (under /data/companion-bt) so it survives
# BluePilot updates and never dirties your openpilot git tree.
#
# Usage on comma:
#   curl -fsSL https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev/comma/install.sh | bash
#   curl -fsSL https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev/comma/install.sh | bash -s -- --uninstall
set -euo pipefail

DEST="/data/companion-bt"
SERVICE="bp-companion-rfcomm.service"
REPO_RAW="${BP_COMPANION_RAW:-https://raw.githubusercontent.com/Camcdonou/bluepilot-companion-screen/dev}"

if [ "${1:-}" = "--uninstall" ]; then
  echo "Removing BluePilot Companion RFCOMM bridge..."
  if command -v systemctl >/dev/null 2>&1; then
    sudo systemctl disable --now "$SERVICE" 2>/dev/null || true
    sudo rm -f "/etc/systemd/system/$SERVICE"
    sudo systemctl daemon-reload 2>/dev/null || true
  fi
  rm -rf "$DEST"
  echo "Removed. Native BluePilot 8 BLE companion is unaffected."
  exit 0
fi

echo "Installing BluePilot Companion Bluetooth RFCOMM add-on to $DEST..."
mkdir -p "$DEST"

if [ -f "$(dirname "$0")/bp_rfcomm_bridge.py" ]; then
  cp "$(dirname "$0")/bp_rfcomm_bridge.py" "$DEST/bp_rfcomm_bridge.py"
else
  curl -fsSL "$REPO_RAW/comma/bp_rfcomm_bridge.py" -o "$DEST/bp_rfcomm_bridge.py"
fi
chmod +x "$DEST/bp_rfcomm_bridge.py"

# Ensure AGNOS Bluetooth is enabled (uses AGNOS's built-in bluetooth-param-watcher)
if [ -d /data/params/d ] && [ "$(cat /data/params/d/BluetoothEnabled 2>/dev/null || true)" != "1" ]; then
  printf '1' > /data/params/d/BluetoothEnabled
  echo "Enabled BluetoothEnabled=1 (AGNOS will start btattach automatically)."
fi

PYTHON="/usr/local/venv/bin/python"
[ -x "$PYTHON" ] || PYTHON="$(command -v python3)"

if command -v systemctl >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
  sudo tee "/etc/systemd/system/$SERVICE" >/dev/null <<EOF
[Unit]
Description=BluePilot Companion Screen Bluetooth RFCOMM Bridge
After=bluetooth.service btattach.service network.target

[Service]
Type=simple
User=comma
ExecStart=$PYTHON -u $DEST/bp_rfcomm_bridge.py --channel 22
Restart=always
RestartSec=3
MemoryMax=64M

[Install]
WantedBy=multi-user.target
EOF
  sudo systemctl daemon-reload
  sudo systemctl enable --now "$SERVICE"
  echo "Installed and started $SERVICE."
  sudo systemctl status "$SERVICE" --no-pager | head -n 12 || true
else
  echo "Installed $DEST/bp_rfcomm_bridge.py (systemd unavailable; run manually with: $PYTHON $DEST/bp_rfcomm_bridge.py)"
fi

echo ""
echo "Done! Pair your Pi screen via BluePilot Settings > Companion > Pair (6-digit code)."
echo "The Pi will automatically connect over RFCOMM channel 22 for map, controls, and rich telemetry."
