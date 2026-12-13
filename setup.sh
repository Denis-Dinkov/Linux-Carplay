#!/bin/sh
# A car head unit on a fresh Ubuntu / Lubuntu: the build tools, DiPlay (CarPlay) and Car Launcher (the home
# screen), tested and installed as packages. Asks for sudo. Run it again after `git pull` to update.
#
#   ./setup.sh               DiPlay + Car Launcher
#   ./setup.sh --chrome      also Google Chrome (the launcher's browser)
#   ./setup.sh --autologin   also start straight into Car Launcher after boot (sddm or LightDM)
#   ./setup.sh --all         all of it
set -eu
cd "$(dirname "$0")"

CHROME=0 AUTOLOGIN=0
for a in "$@"; do
    case $a in
    --chrome) CHROME=1 ;;
    --autologin) AUTOLOGIN=1 ;;
    --all) CHROME=1 AUTOLOGIN=1 ;;
    -h | --help) sed -n '2,8p' "$0" | cut -c3-; exit 0 ;;
    *) echo "setup.sh: unknown option $a (see ./setup.sh --help)" >&2; exit 2 ;;
    esac
done
step() { printf '\n\033[1m== %s\033[0m\n' "$*"; }

step "Build tools and libraries"
sudo apt-get update -qq
sudo apt-get install -y git wget build-essential pkg-config libavcodec-dev libavutil-dev libswscale-dev \
    libswresample-dev libasound2-dev libssl-dev libbluetooth-dev libimobiledevice-dev \
    libgtk-4-dev libx11-dev libxext-dev
[ -f third_party/lvgl/lvgl.h ] || git submodule update --init --depth 1 third_party/lvgl

step "Tests"
make test

step "Packages"
rm -f diplay_*.deb launcher/car-launcher_*.deb
make deb
make launcher-deb
sudo apt-get install -y ./diplay_*.deb ./launcher/car-launcher_*.deb

if [ "$CHROME" = 1 ]; then
    step "Google Chrome"
    if command -v google-chrome >/dev/null; then
        echo "already installed (it updates itself through apt)"
    elif [ "$(dpkg --print-architecture)" != amd64 ]; then
        echo "Google Chrome is only built for amd64; the launcher uses Chromium instead: sudo apt install chromium"
    else
        tmp=$(mktemp -d)
        wget -q -O "$tmp/google-chrome.deb" https://dl.google.com/linux/direct/google-chrome-stable_current_amd64.deb
        sudo apt-get install -y "$tmp/google-chrome.deb"
        rm -rf "$tmp"
    fi
fi

if [ "$AUTOLOGIN" = 1 ]; then
    step "Start into Car Launcher after boot"
    dm=$(basename "$(readlink -f /etc/systemd/system/display-manager.service 2>/dev/null)" .service)
    case $dm in
    sddm)
        # /etc/sddm.conf wins over sddm.conf.d (Lubuntu keeps its autologin there)
        if grep -q '^Session=' /etc/sddm.conf 2>/dev/null; then
            sudo sed -i "s/^Session=.*/Session=car-launcher.desktop/; s/^User=.*/User=$USER/" /etc/sddm.conf
        else
            printf '[Autologin]\nUser=%s\nSession=car-launcher.desktop\n' "$USER" |
                sudo tee /etc/sddm.conf.d/zz-car-launcher.conf >/dev/null
        fi
        echo "sddm logs $USER into Car Launcher" ;;
    lightdm)
        printf '[Seat:*]\nautologin-user=%s\nautologin-session=car-launcher\n' "$USER" |
            sudo tee /etc/lightdm/lightdm.conf.d/90-car-launcher.conf >/dev/null
        echo "LightDM logs $USER into Car Launcher" ;;
    *)
        echo "Display manager '${dm:-none}': pick the \"Car Launcher\" session on the login screen yourself" ;;
    esac
fi

step "Done"
echo "DiPlay $(dpkg-query -W -f='${Version}' diplay) and Car Launcher $(dpkg-query -W -f='${Version}' car-launcher) are installed."
echo "Log out and choose the \"Car Launcher\" session (or reboot, with --autologin)."
echo "Pair the iPhone in the launcher: Settings -> Bluetooth, then tap CarPlay."
