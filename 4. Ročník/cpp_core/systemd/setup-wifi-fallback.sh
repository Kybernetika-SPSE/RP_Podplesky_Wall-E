#!/usr/bin/env bash
set -euo pipefail

# Jednorázový instalační skript pro Jetson Orin Nano (vyžaduje sudo):
# 1. Vytvoří NetworkManager AP profil "walle-ap" (2.4 GHz kanál 6, WPA2-PSK, pevná IP 10.42.0.1/24).
#    Profil má autoconnect=no, aby se nepral s klientskou Wi-Fi (iPhone hotspot / domácí Wi-Fi).
# 2. Nainstaluje /usr/local/bin/walle-wifi-fallback.sh a systemd službu walle-wifi-fallback.service
#    (čeká 10 s na známou Wi-Fi; pokud se nepřipojí, spustí AP hotspot WALL-E).
#
# Použití na Jetsonu:
#   sudo ./setup-wifi-fallback.sh
# Nebo s vlastním SSID / heslem (min. 8 znaků):
#   sudo AP_SSID="WALL-E" AP_PASS="walle2026" ./setup-wifi-fallback.sh

if [[ "$(id -u)" -ne 0 ]]; then
    echo "CHYBA: Spusť tento skript přes sudo." >&2
    exit 1
fi

AP_CON_NAME="${AP_CON_NAME:-walle-ap}"
AP_SSID="${AP_SSID:-WALL-E}"
AP_PASS="${AP_PASS:-walle2026}"
AP_IP="${AP_IP:-10.42.0.1/24}"

if [[ "${#AP_PASS}" -lt 8 ]]; then
    echo "CHYBA: WPA2 heslo (AP_PASS) musí mít alespoň 8 znaků." >&2
    exit 1
fi

if ! command -v dnsmasq >/dev/null 2>&1; then
    echo "[VAROVÁNÍ] Balíček dnsmasq-base není nainstalovaný — bez něj NetworkManager nerozdá DHCP adresy."
    echo "           Nainstaluj ho příkazem: sudo apt-get update && sudo apt-get install -y dnsmasq-base"
fi

WIFI_IF="$(nmcli -t -f DEVICE,TYPE device status | awk -F: '$2 == "wifi" { print $1; exit }')"
if [[ -z "$WIFI_IF" ]]; then
    echo "CHYBA: Nenalezeno žádné Wi-Fi rozhraní v NetworkManageru." >&2
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Smaž případný starý profil se stejným jménem a vytvoř čistý AP profil
if nmcli -t -f NAME connection show | grep -Fxq "$AP_CON_NAME"; then
    echo "[1/3] Odstraňuji starý profil '$AP_CON_NAME'..."
    nmcli connection delete "$AP_CON_NAME"
fi

echo "[1/3] Vytvářím AP profil '$AP_CON_NAME' (SSID='$AP_SSID', IP=$AP_IP, 2.4 GHz ch6) na $WIFI_IF..."
nmcli connection add \
    type wifi \
    ifname "$WIFI_IF" \
    con-name "$AP_CON_NAME" \
    autoconnect no \
    ssid "$AP_SSID"

# 2.4 GHz (band bg, kanál 6) je na Jetson Orin Nano (RTL8822CE) 100% stabilní bez DFS problémů
nmcli connection modify "$AP_CON_NAME" \
    802-11-wireless.mode ap \
    802-11-wireless.band bg \
    802-11-wireless.channel 6 \
    wifi-sec.key-mgmt wpa-psk \
    wifi-sec.psk "$AP_PASS" \
    ipv4.method shared \
    ipv4.addresses "$AP_IP" \
    ipv6.method disabled

echo "[2/3] Instaluji /usr/local/bin/walle-wifi-fallback.sh a systemd službu..."
install -m 0755 "$SCRIPT_DIR/walle-wifi-fallback.sh" /usr/local/bin/walle-wifi-fallback.sh
install -m 0644 "$SCRIPT_DIR/walle-wifi-fallback.service" /etc/systemd/system/walle-wifi-fallback.service

echo "[3/3] Aktivuji walle-wifi-fallback.service..."
systemctl daemon-reload
systemctl enable walle-wifi-fallback.service

echo ""
echo "================================================================"
echo "  HOTOVO! WALL-E 10s Wi-Fi Fallback je nainstalovaný."
echo "  - Po startu čeká 10 s na uloženou Wi-Fi (iPhone / domácí)."
echo "  - Když se nepřipojí, spustí vlastní síť:"
echo "      SSID:      $AP_SSID"
echo "      Heslo:     $AP_PASS"
echo "      Dashboard: http://10.42.0.1:8080"
echo "      SSH:       ssh tomas@10.42.0.1"
echo "  - Ruční přepnutí zpět na klientskou Wi-Fi:"
echo "      sudo nmcli connection down $AP_CON_NAME"
echo "================================================================"
