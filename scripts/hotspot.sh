#!/bin/sh
# Starts the head unit's Wi-Fi hotspot for wireless CarPlay (hostapd + udhcpd), then diplay.
# Untested on the Bonroad unit: the AIC8800DL driver must support AP mode on the interface.
#   scripts/hotspot.sh wlan0 "DiPlay" "a-long-passphrase" 36 AA:BB:CC:DD:EE:FF [extra diplay options]
set -eu
IFACE=$1 SSID=$2 PASS=$3 CHANNEL=$4 PHONE=$5
shift 5
ADDR=192.168.77.1
RUN=/tmp/diplay-hotspot
mkdir -p $RUN
# 5 GHz when the channel is 36 or above; DiPlay found 5 GHz smoother when nothing else shares the radio.
if [ "$CHANNEL" -ge 36 ]; then MODE=a; else MODE=g; fi
cat > $RUN/hostapd.conf <<CONF
interface=$IFACE
ssid=$SSID
hw_mode=$MODE
channel=$CHANNEL
ieee80211n=1
ieee80211ac=1
wmm_enabled=1
auth_algs=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=$PASS
CONF
cat > $RUN/udhcpd.conf <<CONF
start 192.168.77.10
end 192.168.77.50
interface $IFACE
opt subnet 255.255.255.0
opt router $ADDR
lease_file $RUN/leases
CONF
touch $RUN/leases
ip link set "$IFACE" up
ip addr flush dev "$IFACE"
ip addr add $ADDR/24 dev "$IFACE"
hostapd -B -P $RUN/hostapd.pid $RUN/hostapd.conf
udhcpd $RUN/udhcpd.conf
exec "$(dirname "$0")/../diplay" -w "$IFACE" -S "$SSID" -K "$PASS" -C "$CHANNEL" -B "$PHONE" "$@"
