# Hand-off: audit of the car head unit, and what to improve in its UI/UX

Goal of the next session: review what was built on the `car-ui` branch (DiPlay + Car Launcher), find bugs
and risks, and make a ranked list of UI/UX improvements for driving. Audit first, change code only after
the user agrees on what to change.

The user writes in transliterated Bulgarian; answer in Bulgarian. UI text is Bulgarian.

## Getting the code

- Repo `Denis-Dinkov/Linux-Carplay`, branch **`car-ui`** (head 4451044 or later). `main` (66f43e2) is the
  version before the launcher.
- `origin/car-ui` on GitHub is an **old, pre-rebase** car-ui (817a7a7). The local `car-ui` was rebased onto
  `main`, so publishing it needs `git push --force-with-lease origin car-ui`. Only the user decides that.
- Until it is pushed, copies of the branch: `/home/denis/Documents/Linux-Carplay-car-ui` (worktree on the
  dev laptop) and `~/Linux-Carplay` on the Celeron (clean checkout of `car-ui`).
- A new machine: `./setup.sh --all` (see the top README). Build/test only: `make test`, `make deb`,
  `make launcher-deb`.

## What is there

| Part | Where | What |
|---|---|---|
| DiPlay receiver | `src/`, `packaging/diplay-helper`, `packaging/diplay-app` | CarPlay over Wi-Fi/USB, draws on the console (DRM) while live |
| Car Launcher | `launcher/` (own README) | GTK 4 / C home screen in an openbox X session; CarPlay, Chrome, terminal, settings |
| Launcher UI | `launcher/src/car-launcher.c` (~1900 lines), `launcher/data/style.css` | all pages in one file; CSS in `u` units (1u = 1px at 800x480) |
| Bluetooth | `launcher/src/bluez.c` | BlueZ D-Bus: scan, pair with a confirmed code (own Agent1), connect, forget |
| Wi-Fi, sound, screen | `launcher/src/system.c` | nmcli, wpctl, xrandr, logind |
| CarPlay control | `launcher/src/carplay.c` | runs the helper with DiPlay's settings, maps its log lines to states |
| Contract test | `tests/test_launcher_contract.py` | launcher vs helper options, stdin commands, log lines |
| Setup | `setup.sh` | apt deps, tests, both .debs, `--chrome`, `--autologin` |
| Old LVGL UI | `src/ui.c`, `packaging/diplay-kiosk.service` | the fbdev home screen from before; superseded by the launcher, kiosk unit disabled |

Pictures without hardware, at any size:

```bash
cd launcher && make
./car-launcher --shot 800x480:home.png
./car-launcher --shot 1024x600:s.png:sound   # home sound display bluetooth wifi carplay system sheet toast pair password
./car-launcher --window 800x480              # a live window next to a running launcher; no CarPlay
```

## State on the car laptop (Celeron)

- Toshiba CL10, Celeron N3050 (2 cores), 2 GB RAM, Lubuntu 26.04, monitor HDMI-3 2560x1440 (the car
  screen will be 6.5", 800x480 or 1024x600). `ssh 192.168.0.111` works only while CarPlay is not running
  (the one Wi-Fi card becomes CarPlay's hotspot). X is `:0`; XAUTHORITY: read it from openbox's
  `/proc/<pid>/environ`. Timezone is EST, so its clock is 8 h off from the user's.
- Installed: diplay 1+202612122105, car-launcher 0+202612130417, Google Chrome. sddm autologins into
  the Car Launcher session; CarPlay connects on start (`connect_on_open`).
- Test helpers there in `~/cltest/` (`click X Y` / `key` / `raise` via XTest, `grab.py` screenshots,
  `env.sh`). Use a `--window` instance for clicking around; never close the user's own windows.
- `~/car-launcher` on the Celeron is an old copy from before the monorepo; can be deleted.

## Verified, and not

Verified on the Celeron:
- **Launcher basics:** autostart in its own session, the pages, and the round Home pill raising the launcher.
- **Bluetooth and Wi-Fi:** the Bluetooth scan and device lists, and the Wi-Fi list with its password sheet.
- **Return from CarPlay:** the black screen after CarPlay is fixed. The refresh waits for X's `Resuming AIGLX` line, retries and falls back to `--auto`. Two returns in a row were fine.

Not verified:
- **Pairing and joining:** a real Bluetooth pairing from the launcher, and a real Wi-Fi join (it drops ssh).
- **Setup end to end:** `setup.sh` with its sudo steps on a fresh machine. Its build and test steps passed on a fresh clone.
- **Wired CarPlay:** CarPlay over USB from the launcher.
- **Real screen:** an actual 800x480 / 1024x600 panel and touch screen.

Log of every CarPlay run: `~/.cache/car-launcher/carplay.log` (previous run `.old`), synced to disk.

## Known findings to start the audit from

1. **Blink when coming back from CarPlay** (user report, latest). From the log the screen comes back in two
   steps: X sets its mode again (~1.6 s after `screen: back to console`; the launcher's main loop waits on
   X that long), then the launcher's off/on refresh, a second monitor resync. No `FIFO underrun` was in
   the kernel log on those returns. Options: refresh only when the kernel logged an underrun after the
   return (`journalctl -k` is readable by the user), or keep it always (safe) — the user decides.
   Settings → Екран → „Опресняване на екрана“ turns it off.
2. **Helper killed while CarPlay holds the console:** `screen.c` gives the VT back on signals, but a
   SIGKILL or crash leaves the console on screen and the launcher cannot `chvt` without root. Check what
   the launcher shows and whether the helper or a polkit rule could recover.
3. **`car-launcher.c` is one 1900-line file:** pages, sheets, X11 helpers, CarPlay state. A split by page
   would make review and UI work easier.
4. **Package versions:** inside the monorepo the launcher takes DiPlay's tags (`1+date`); built outside
   git it was `0+date`. Once a `1+` is installed, an old-style `0+` build looks older to apt. Build from
   the repo only.
5. **Old LVGL UI** (`src/ui.c` changes, `diplay-kiosk.service`, `--ui` in the helper) is dead weight
   next to the launcher; decide whether to remove it.
6. **Celeron timezone** EST (not changed; the user's call).

## UI/UX review: what to look at

The bar is a car head unit for a driver: Apple's CarPlay / HIG for cars, glanceable, two taps to anything.

- **Shots of every page:** take `--shot` at 800x480, 1024x600 and 2560x1440 and review them side by side.
- **Size and spacing:** touch targets (at least 60u tall now), spacing, text size at arm's length.
- **Contrast:** day (light) and night (dark) themes. Does the theme follow the time of day?
- **Bulgarian text:** long labels, truncation, tone of the messages in `carplay.c` rules.
- **Feedback:** pressed states, the toast, sheets, and what the CarPlay tile shows while connecting or failing.
- **Motion:** page transitions, the start-up cascade, and the 1.6 s wait on return. Can the launcher show at once?
- **Navigation:**
  - the Home pill's place and size;
  - the swipe from the left edge;
  - getting out of Chrome and the terminal with touch only;
  - no keyboard in the car: Wi-Fi passwords need an on-screen keyboard (none yet).
- **Glanceable status:** clock, Wi-Fi/hotspot, Bluetooth, volume. Is anything missing a driver wants (phone battery, now playing)?

## Constraints

- **Git:**
  - Commit as the repo's author with `git -c user.name="Denis Dinkov" -c user.email=<the author's address>`. Never change global git config.
  - End commit messages with the Co-Authored-By line.
  - Push only when the user asks.
- **Privacy:** keep the user's e-mail out of anything sent to outside services.
- **sudo and the machine:** the user runs every sudo command, and passwords are never typed by Claude. Don't overwrite SSH keys.
- **Celeron:** never change the monitor resolution by itself. Leave `~/.config/autostart/screen-6.5.desktop` alone.
