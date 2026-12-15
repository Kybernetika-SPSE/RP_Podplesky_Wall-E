#!/usr/bin/env bash
set -euo pipefail

# WALL-E Wi-Fi AP Fallback (Jetson Orin Nano / NetworkManager)
# Po startu počká WAIT_SECONDS (výchozí 10 s), zda se Jetson připojí k uložené
# klientské Wi-Fi (např. iPhone hotspot nebo domácí Wi-Fi). Pokud se do 10 s
# nepřipojí, automaticky zapne vlastní AP hotspot "walle-ap" (IP 10.42.0.1).

AP_CON_NAME="${AP_CON_NAME:-walle-ap}"
WAIT_SECONDS="${WAIT_SECONDS:-10}"

find_wifi_iface() {
    nmcli -t -f DEVICE,TYPE device status | awk -F: '$2 == "wifi" { print $1; exit }'
}

WIFI_IF=""
for _ in $(seq 1 5); do
    WIFI_IF="$(find_wifi_iface || true)"
    if [[ -n "$WIFI_IF" ]]; then
        break
    fi
    sleep 1
done

if [[ -z "$WIFI_IF" ]]; then
    echo "[WALL-E WiFi] Žádné Wi-Fi rozhraní nebylo nalezeno — končím." >&2
    exit 0
fi

# Pomocný rescan hned po startu (rychlejší detekce iPhone hotspotu)
nmcli device wifi rescan ifname "$WIFI_IF" 2>/dev/null || true

echo "[WALL-E WiFi] Rozhraní $WIFI_IF: čekám až ${WAIT_SECONDS} s na známou Wi-Fi..."
for sec in $(seq 1 "$WAIT_SECONDS"); do
    STATE="$(nmcli -t -f DEVICE,STATE device status | awk -F: -v dev="$WIFI_IF" '$1 == dev { print $2; exit }')"
    ACTIVE_CON="$(nmcli -t -f DEVICE,CONNECTION device status | awk -F: -v dev="$WIFI_IF" '$1 == dev { print $2; exit }')"

    if [[ "$STATE" == "connected" && -n "$ACTIVE_CON" && "$ACTIVE_CON" != "$AP_CON_NAME" ]]; then
        IP_ADDR="$(ip -4 -o addr show dev "$WIFI_IF" | awk '{print $4}' | head -n 1 || true)"
        echo "[WALL-E WiFi] Připojeno ke klientské síti '$ACTIVE_CON' ($IP_ADDR) po ${sec} s — AP fallback není potřeba."
        exit 0
    fi
    sleep 1
done

# Pokud se do 10 s nepřipojilo, zapni vlastní AP hotspot
if ! nmcli -t -f NAME connection show | grep -Fxq "$AP_CON_NAME"; then
    echo "[WALL-E WiFi] CHYBA: Profil '$AP_CON_NAME' neexistuje. Spusť nejprve setup-wifi-fallback.sh." >&2
    exit 1
fi

echo "[WALL-E WiFi] Do ${WAIT_SECONDS} s nebyla nalezena známá Wi-Fi — zapínám AP hotspot '$AP_CON_NAME' (10.42.0.1)..."
nmcli connection up "$AP_CON_NAME"
echo "[WALL-E WiFi] AP hotspot '$AP_CON_NAME' je aktivní na http://10.42.0.1:8080"
