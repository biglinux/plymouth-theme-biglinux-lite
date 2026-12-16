#!/bin/bash
# Shows the theme in a window, without rebooting or changing the default theme.
# Usage (inside the graphical session): sudo make install && sudo ./tools/test.sh
set -u

[[ $EUID -eq 0 ]] || { echo "Run with sudo."; exit 1; }
[[ -n ${DISPLAY:-} ]] || DISPLAY=:0
export DISPLAY
if [[ -z ${XAUTHORITY:-} && -n ${SUDO_USER:-} ]]; then
	XAUTHORITY=$(getent passwd "$SUDO_USER" | cut -d: -f6)/.Xauthority
fi
export XAUTHORITY

if plymouth --ping 2>/dev/null; then
	echo "A plymouthd is already running."
	exit 1
fi

plymouthd --no-daemon --kernel-command-line="splash plymouth.splash=biglinux-lite plymouth.ignore-serial-consoles" &
daemon=$!
trap 'plymouth quit 2>/dev/null; wait "$daemon" 2>/dev/null' EXIT
sleep 1
plymouth show-splash
sleep 4
for message in "Starting Network Manager..." "Started Bluetooth service." "Reached target Multi-User System."; do
	plymouth display-message --text="$message"
	sleep 0.8
done
echo "Type any password in the Plymouth window and press Enter."
plymouth ask-for-password --prompt="Test password (it is not checked)" >/dev/null
sleep 3
