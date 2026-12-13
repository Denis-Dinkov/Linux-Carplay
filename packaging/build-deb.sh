#!/bin/sh
# Builds car-launcher_<version>_<arch>.deb.   make deb;  sudo apt install ./car-launcher_*.deb
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
# A release tag on this commit (v1 -> 1), else the last release plus the build time, so test builds upgrade.
if [ -z "${VERSION:-}" ]; then
    TAG=$(git describe --tags --exact-match --match 'v[0-9]*' 2>/dev/null || true)
    if [ -n "$TAG" ] && git diff --quiet HEAD; then VERSION=${TAG#v}
    else LAST=$(git describe --tags --abbrev=0 --match 'v[0-9]*' 2>/dev/null || echo v0); VERSION=${LAST#v}+$(date +%Y%m%d%H%M)
    fi
fi
ARCH=$(dpkg --print-architecture)
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
chmod 755 "$STAGE"

install -Dm755 car-launcher "$STAGE/usr/bin/car-launcher"
install -Dm755 data/car-launcher-session "$STAGE/usr/lib/car-launcher/car-launcher-session"
install -Dm644 data/car-launcher.desktop "$STAGE/usr/share/xsessions/car-launcher.desktop"
install -Dm644 data/style.css "$STAGE/usr/share/car-launcher/style.css"
install -Dm644 data/openbox.xml "$STAGE/usr/share/car-launcher/openbox.xml"
for f in data/icons/hicolor/scalable/apps/*.svg; do
    install -Dm644 "$f" "$STAGE/usr/share/car-launcher/icons/hicolor/scalable/apps/$(basename "$f")"
done
for f in data/Roboto-*.ttf; do install -Dm644 "$f" "$STAGE/usr/share/fonts/truetype/car-launcher/$(basename "$f")"; done
install -Dm644 data/LICENSE-Roboto.txt "$STAGE/usr/share/doc/car-launcher/LICENSE-Roboto.txt"
install -Dm644 README.md "$STAGE/usr/share/doc/car-launcher/README.md"

mkdir -p "$STAGE/DEBIAN"
cat > "$STAGE/DEBIAN/control" <<CONTROL
Package: car-launcher
Version: $VERSION
Architecture: $ARCH
Maintainer: Car Launcher <car-launcher@localhost>
Section: x11
Priority: optional
Depends: libgtk-4-1, libx11-6, libxext6, openbox, x11-xserver-utils, diplay
Recommends: qterminal | x-terminal-emulator, wireplumber, bluez, network-manager, librsvg2-common
Suggests: google-chrome-stable
Description: Home screen for a car head unit
 A full-screen launcher for a small X session: CarPlay (through DiPlay), a
 browser, a terminal, and the car's sound, screen, Bluetooth and Wi-Fi
 settings, sized for an 800x480 screen and scaled to any other.
CONTROL
cat > "$STAGE/DEBIAN/postinst" <<'POSTINST'
#!/bin/sh
set -e
command -v fc-cache >/dev/null && fc-cache -f /usr/share/fonts/truetype/car-launcher >/dev/null 2>&1 || true
POSTINST
chmod 755 "$STAGE/DEBIAN/postinst"

OUT="$ROOT/car-launcher_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "$STAGE" "$OUT" >/dev/null
echo "built $OUT"
echo "install:  sudo apt install $OUT"
