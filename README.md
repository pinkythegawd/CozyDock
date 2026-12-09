<div align="center">

<img src="docs/hero.png" alt="CozyDock — a cozy desk for your 3DS" width="100%">

# 🌙 CozyDock

**A cozy desk clock, Pomodoro timer & Lo-Fi player for the Nintendo 3DS.**

*Turn your handheld into a warm, rainy-night study desk — sakura skies, amber moons,
soft beats and streaming lo-fi radio, right on the dual screens you already love.*

[![Release](https://img.shields.io/github/v/release/pinkythegawd/CozyDock?style=flat-square&color=FF5C93&label=%F0%9F%9A%80%20release)](https://github.com/pinkythegawd/CozyDock/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/pinkythegawd/CozyDock/build.yml?branch=main&style=flat-square&label=%E2%9A%99%EF%B8%8F%20build)](https://github.com/pinkythegawd/CozyDock/actions/workflows/build.yml)
[![License](https://img.shields.io/github/license/pinkythegawd/CozyDock?style=flat-square&color=50FA7B&label=%F0%9F%93%84%20license)](LICENSE)
[![Platform](https://img.shields.io/badge/🎮%20Nintendo%203DS%20%7C%202DS-Old%20%26%20New-FFB86C?style=flat-square)](https://github.com/pinkythegawd/CozyDock)
[![Homebrew](https://img.shields.io/badge/libctru%20·%20citro2d-Homebrew%20SDK-8E95B0?style=flat-square)](https://devkitpro.org)

</div>

---

## ✨ Features

| | |
|---|---|
| 🕒 **Desk clock** | Large dual-screen clock with 12 h / 24 h modes, PM pill and subtle spectrum accent |
| 🍅 **Pomodoro** | Full work / short break / long break cycle tracking, pause & skip, auto-cycles |
| 🎵 **Lo-Fi MP3 player** | Plays your own beats from `sdmc:/3ds/CozyDock/music/` with a tabbed library UI |
| 📻 **Internet radio** | Stream your favorite lo-fi stations from `stations.json` with live **ICY metadata** ticker |
| 🌧 **Cozy ambience** | Lo-Fi Dark Mode palette (#10121C · sakura · amber · mint), particle rain, glassy panels |
| 💾 **Persistent state** | Settings, volume, pomodoro stats and stations are saved & restored automatically |
| 🔇 **DSP-aware** | Graceful fallback when the DSP audio service isn't available (no dsiware cfw required) |
| 🥔 **Old 3DS friendly** | armv6k build, 128 KB streaming ring buffer, light particles — smooth even on o3DS |

<div align="center">
  <img src="meta/icon.png" alt="CozyDock Home Menu icon" width="96">
  <br><sub><b>Home Menu icon</b> — glowing crescent over a lo-fi skyline</sub>
</div>

---

## 🚀 Installation

### Option A — CIA (installs to the HOME Menu) ⭐ recommended

1. Grab **`CozyDock.cia`** from the [latest release](https://github.com/pinkythegawd/CozyDock/releases/latest)
2. Copy it to your SD card and install it with **[FBI](https://github.com/Steveice10/FBI)** (*Remote install* or *SD install*)
3. Find CozyDock on your HOME Menu — complete with its animated banner & lo-fi chime 🌸

### Option B — 3DSX (runs from the Homebrew Launcher)

1. Grab **`CozyDock.3dsx`** (+ `CozyDock.smdh`) from the [latest release](https://github.com/pinkythegawd/CozyDock/releases/latest)
2. Copy it to `sdmc:/3ds/CozyDock/` on your SD card
3. Launch it from the **Homebrew Launcher**

> 💡 **No internet? No problem.** CozyDock works fully offline with local MP3s —
> the radio tab simply waits for a connection.

---

## 🎮 Controls

| Button | Action |
|---|---|
| ⬆️ / ⬇️ | Volume +10 % / −10 % |
| ⬅️ (**L**) / ➡️ (**R**) | Previous / next tab |
| **A** | Pause / resume the Pomodoro |
| **B** | Reset the Pomodoro |
| **Y** | Skip the current phase |
| **X** | Play / pause music (or start the first local track) |
| **START** | Exit to the Homebrew Launcher |
| 👆 **Touch** | Tab bar, focus presets, volume slider, music list, station list |
| 🌙 | Tap anything to wake the bottom screen after auto-dim |

---

## ⚙️ Configuration

Everything lives in `sdmc:/3ds/CozyDock/` — created on first launch:

```
sdmc:/3ds/CozyDock/
├── settings.json     # clock format, volume, theme, bottom-screen auto-dim…
├── stations.json     # your internet radio presets (edit freely!)
├── stats.json        # pomodoro history & streaks
├── music/            # drop your .mp3 files here 🎧
└── error.log         # diagnostic log (only grows when something goes wrong)
```

**Adding a radio station** — just append to `stations.json`:

```json
{ "name": "Lo-Fi Beats", "url": "https://example.com/stream.mp3" }
```

Any MP3 or AAC **Shoutcast / Icecast** stream works; the now-playing ticker
follows live ICY song metadata when the station sends it.

---

## 🏗️ Building from source

Prerequisites: [devkitARM](https://devkitpro.org/wiki/Getting_Started) with the
3DS toolchain, plus the portlibs packages:

```bash
# install the toolchain (Debian/Ubuntu/WSL)
sudo apt-get install devkitpro-pacman   # see devkitPro wiki for setup
sudo dkp-pacman -S 3ds-dev 3ds-mpg123 3ds-curl 3ds-mbedtls 3ds-jansson

# build (.3dsx + .cia)
git clone https://github.com/pinkythegawd/CozyDock.git
cd CozyDock
export DEVKITPRO=/opt/devkitpro
export DEVKITARM=$DEVKITPRO/devkitARM
make -j$(nproc)
```

> ℹ️ `makerom` and `bannertool` were removed from the devkitPro repos. The
> Makefile accepts `MAKEROM=` / `BANNERTOOL=` overrides — point them at
> prebuilt binaries from
> [Project_CTR releases](https://github.com/3DSGuy/Project_CTR/releases) and
> [3ds-bannertool releases](https://github.com/carstene1ns/3ds-bannertool/releases).
> (CI does exactly that — see [.github/workflows/build.yml](.github/workflows/build.yml).)

Output: `CozyDock.3dsx`, `CozyDock.smdh`, `CozyDock.cia`.

### Project structure

```
CozyDock/
├── source/           # 8 C++17 translation units (app, audio, scenes, ui…)
├── include/          # matching headers
├── meta/             # SMDH icon, HOME Menu banner + banner audio
├── docs/             # repo imagery
└── .github/          # CI: builds .3dsx + .cia on every push
```

---

## 🗺️ Roadmap

- [ ] Screenshots & themes beyond the sakura night
- [ ] Sleep timer for the radio
- [ ] Scrobbled stats view
- [ ] New3DS high-spec particle mode

---

## 🤝 Credits

Built with the open homebrew stack: **[libctru](https://github.com/devkitPro/libctru)** ·
**[citro2d](https://github.com/devkitPro/3ds-examples)** ·
**[mpg123](https://www.mpg123.de/)** · **[libcurl](https://curl.se/)** ·
**[mbedTLS](https://www.trustedfirmware.org/projects/mbed-tls/)** ·
**[jansson](https://github.com/akheron/jansson)** —
packaged by the **[devkitPro](https://devkitpro.org)** toolchain.

**CozyDock** © 2026 **MikePinku** ([@pinkythegawd](https://github.com/pinkythegawd)) —
released under the [MIT License](LICENSE).
*Made with 🌸, rain and a warm cup of something.*
