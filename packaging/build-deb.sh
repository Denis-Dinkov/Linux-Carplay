#!/bin/sh
# Builds diplay_<version>_<arch>.deb: the DiPlay app (menu entry, window, settings) plus the receiver.
#   make deb            (or: packaging/build-deb.sh)
#   sudo apt install ./diplay_*.deb
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
# Version: a release tag on this commit with nothing changed (v1 -> 1), else the last release plus the build
# time (1+202612131200), which apt sorts after the release, so a newer test build always upgrades.
if [ -z "${VERSION:-}" ]; then
    TAG=$(git describe --tags --exact-match --match 'v[0-9]*' 2>/dev/null || true)
    if [ -n "$TAG" ] && git diff --quiet HEAD; then
        VERSION=${TAG#v}
    else
        LAST=$(git describe --tags --abbrev=0 --match 'v[0-9]*' 2>/dev/null || echo v0)
        VERSION=${LAST#v}+$(date +%Y%m%d%H%M)
    fi
fi
ARCH=$(dpkg --print-architecture)
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
chmod 755 "$STAGE"

make diplay IMD=1

APP_ID=io.github.DenisDinkov.DiPlay
install -Dm755 diplay "$STAGE/usr/lib/diplay/diplay"
install -Dm755 usbmuxd_carplay.so "$STAGE/usr/lib/diplay/usbmuxd_carplay.so"
install -Dm755 packaging/diplay-helper "$STAGE/usr/lib/diplay/diplay-helper"
for f in assets/ic_carplay.png assets/fonts/*; do install -Dm644 "$f" "$STAGE/usr/lib/diplay/$f"; done # the console UI
install -Dm644 packaging/diplay-kiosk.service "$STAGE/usr/lib/systemd/system/diplay-kiosk.service" # not enabled
install -Dm755 packaging/diplay-app "$STAGE/usr/bin/diplay-app"
sed -i "s/@VERSION@/$VERSION/" "$STAGE/usr/bin/diplay-app"
ln -s ../lib/diplay/diplay "$STAGE/usr/bin/diplay" # the command line program, for advanced use
install -Dm644 mfi/certificate.p7b "$STAGE/usr/share/diplay/mfi/certificate.p7b"
install -Dm600 mfi/identity.pk8 "$STAGE/usr/share/diplay/mfi/identity.pk8"
install -Dm644 packaging/$APP_ID.desktop "$STAGE/usr/share/applications/$APP_ID.desktop"
install -Dm644 packaging/$APP_ID.png "$STAGE/usr/share/icons/hicolor/192x192/apps/$APP_ID.png" # DiPlay's icon
install -Dm644 packaging/car-button.png "$STAGE/usr/share/diplay/car-button.png" # the car button in CarPlay's dock
for f in packaging/icons/*.svg; do install -Dm644 "$f" "$STAGE/usr/share/diplay/icons/$(basename "$f")"; done
install -Dm644 packaging/$APP_ID.policy "$STAGE/usr/share/polkit-1/actions/$APP_ID.policy"
install -Dm644 README.md "$STAGE/usr/share/doc/diplay/README.md"
install -Dm644 LICENSE "$STAGE/usr/share/doc/diplay/copyright"

# Library packages the two binaries link against (what dpkg-shlibdeps would find).
LIBS=$(for f in diplay usbmuxd_carplay.so; do
    objdump -p "$f" | awk '/NEEDED/{print $2}'
done | sort -u | while read -r lib; do
    path=$(ldconfig -p | awk -v l="$lib" '$1 == l {print $NF; exit}')
    [ -n "$path" ] && dpkg -S "$(readlink -f "$path")" 2>/dev/null | head -1 | cut -d: -f1
done | sort -u | paste -sd, - | sed 's/,/, /g')

mkdir -p "$STAGE/DEBIAN"
cat > "$STAGE/DEBIAN/control" <<CONTROL
Package: diplay
Version: $VERSION
Architecture: $ARCH
Maintainer: DiPlay for Linux <diplay@localhost>
Section: utils
Priority: optional
Depends: $LIBS, usbmuxd, python3, python3-gi, gir1.2-gtk-4.0, gir1.2-adw-1, pkexec | policykit-1, alsa-utils, iw, wpasupplicant, dnsmasq-base
Recommends: network-manager, bluez, intel-media-va-driver | mesa-va-drivers | va-driver-all
Homepage: https://github.com/shihabal3amri/DiPlay
Description: CarPlay receiver (Linux port of DiPlay)
 Shows the iPhone's CarPlay on this computer's screen, over a USB cable or
 wirelessly (Bluetooth + the Wi-Fi this computer is on). Start it from the
 DiPlay entry in the applications menu.
CONTROL

# NetworkManager must leave DiPlay's access point interface alone: it grabbed it the moment it appeared and
# the card then refused to bring it up ("Device or resource busy").
install -d -m 755 "$STAGE/etc" "$STAGE/etc/NetworkManager" "$STAGE/etc/NetworkManager/conf.d"
printf '[keyfile]\nunmanaged-devices=interface-name:diplayap\n' > "$STAGE/etc/NetworkManager/conf.d/90-diplay.conf"
chmod 644 "$STAGE/etc/NetworkManager/conf.d/90-diplay.conf"
# While CarPlay owns a console the desktop session is inactive, and WirePlumber would drop Bluetooth speakers.
install -d -m 755 "$STAGE/etc/wireplumber" "$STAGE/etc/wireplumber/wireplumber.conf.d"
printf 'wireplumber.profiles = {\n  main = {\n    monitor.bluez.seat-monitoring = disabled\n  }\n}\n' \
    > "$STAGE/etc/wireplumber/wireplumber.conf.d/90-diplay-bluetooth.conf"
chmod 644 "$STAGE/etc/wireplumber/wireplumber.conf.d/90-diplay-bluetooth.conf"
cat > "$STAGE/DEBIAN/postinst" <<'POSTINST'
#!/bin/sh
set -e
mkdir -p /var/lib/diplay && chmod 700 /var/lib/diplay
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t /usr/share/icons/hicolor || true
command -v update-desktop-database >/dev/null && update-desktop-database -q /usr/share/applications || true
command -v nmcli >/dev/null && nmcli general reload conf >/dev/null 2>&1 || true
POSTINST
cat > "$STAGE/DEBIAN/postrm" <<'POSTRM'
#!/bin/sh
set -e
# diplay -u leaves a runtime usbmuxd drop-in in /run; take it out with the package.
if [ -e /run/systemd/system/usbmuxd.service.d/diplay-carplay.conf ]; then
    rm -f /run/systemd/system/usbmuxd.service.d/diplay-carplay.conf
    systemctl daemon-reload >/dev/null 2>&1 || true
fi
if [ "$1" = purge ]; then rm -rf /var/lib/diplay; fi
POSTRM
chmod 755 "$STAGE/DEBIAN/postinst" "$STAGE/DEBIAN/postrm"

OUT="$ROOT/diplay_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "$STAGE" "$OUT" >/dev/null
echo "built $OUT"
echo "install:  sudo apt install $OUT"
