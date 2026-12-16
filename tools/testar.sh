#!/bin/bash
# Mostra o tema numa janela, sem reiniciar e sem mudar o tema padrão.
# Uso (dentro da sessão gráfica): sudo make install && sudo ./tools/testar.sh
set -u

[[ $EUID -eq 0 ]] || { echo "Execute com sudo."; exit 1; }
[[ -n ${DISPLAY:-} ]] || DISPLAY=:0
export DISPLAY
if [[ -z ${XAUTHORITY:-} && -n ${SUDO_USER:-} ]]; then
	XAUTHORITY=$(getent passwd "$SUDO_USER" | cut -d: -f6)/.Xauthority
fi
export XAUTHORITY

if plymouth --ping 2>/dev/null; then
	echo "Já existe um plymouthd em execução."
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
echo "Digite qualquer senha na janela do Plymouth e pressione Enter."
plymouth ask-for-password --prompt="Senha de teste (não é verificada)" >/dev/null
sleep 3
