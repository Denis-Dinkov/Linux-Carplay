# Car Launcher

The home screen of a car head unit built from an old laptop: one full-screen launcher on a small X
session (openbox, no desktop), with

- **CarPlay** through DiPlay, the rest of this repository (its root helper,
  `/usr/lib/diplay/diplay-helper`, with the settings DiPlay's window saved),
- **Chrome** (Google Chrome, else Chromium), started with flags that keep it small on 2 GB of RAM,
- a **terminal** (qterminal),
- the car's own settings: sound (volume, mute, output), screen (brightness, theme, resolution only when
  you pick one, with a 15 s undo), Bluetooth (on/off; scan, pair with a code you confirm, connect,
  forget, through BlueZ), Wi-Fi (the networks around, join with a password, home Wi-Fi back), CarPlay,
  system (memory, temperature, sleep, restart, power off, back to the desktop).

UI text is Bulgarian. The layout is made for an 800x480 screen and scaled to the real one, so it looks
the same at 1024x600 or 2560x1440; the monitor's resolution is never changed by itself. GTK 4 draws with
the GPU, which keeps the transitions smooth on a Celeron.

CarPlay and Chrome do not run together (memory, and the laptop's only Wi-Fi card is CarPlay's hotspot):
opening Chrome stops CarPlay and gives the Wi-Fi back to the home network; opening CarPlay closes Chrome.
When CarPlay hands the screen back, the launcher sets the same display mode again (off and on), which
cures the black screen i915 sometimes leaves (`pipe C FIFO underrun`). Settings → Екран turns that off.

Mouse and touch both work: the session shows a pointer sized for the screen (24 px at 800x480, up to 48 px),
buttons light up under the mouse, and a finger hides the pointer and the hover look until the mouse moves
again. Targets are at least 60 px tall at 800x480; in Settings a swipe from the left edge goes home.

From any other window, the round Home button in the bottom-left corner, or the Super key, brings the
launcher back.

While the Bluetooth page is open the car scans, is visible to phones for 3 minutes and answers pairing
requests itself (a sheet shows the code); leaving the page stops all of it, and starting CarPlay leaves
pairing to DiPlay.

## Build and install

A new machine: `./setup.sh --all` at the top of the repository (DiPlay, this launcher, Chrome, autologin).
Only the launcher, from the top of the repository:

```bash
sudo apt install build-essential libgtk-4-dev libx11-dev libxext-dev
make launcher-deb
sudo apt install ./launcher/car-launcher_*.deb
```

`make test` at the top runs this folder's tests too, and `tests/test_launcher_contract.py`: the helper
options, stdin commands and log lines the launcher relies on must still be there in DiPlay.

## Start it after boot

`./setup.sh --autologin` does this. By hand: pick **Car Launcher** as the session on the login screen, or make
it sddm's autologin session. Lubuntu
keeps its autologin in `/etc/sddm.conf`, which wins over `/etc/sddm.conf.d/`, so change it there:

```bash
sudo sed -i 's/^Session=.*/Session=car-launcher.desktop/' /etc/sddm.conf && sudo systemctl restart sddm
```

Back to LXQt: the same with `Session=Lubuntu`. With sddm's `Relogin=true`, logging out of the launcher
starts it again rather than showing the login screen.

## Trying it

In this folder, after `make`:

```bash
./car-launcher --window 800x480            # in a window, next to a running launcher; no CarPlay
./car-launcher --shot 800x480:home.png     # a picture of a page and exit
./car-launcher --shot 1024x600:s.png:sound # pages: home sound display bluetooth wifi carplay system sheet toast pair password
```

`CAR_LAUNCHER_DATA` points at another `data/` folder; `CAR_LAUNCHER_HELPER` and `CAR_LAUNCHER_PKEXEC`
replace DiPlay's helper and pkexec (tests).

Roboto is under the Apache License 2.0 (`data/LICENSE-Roboto.txt`).
