# Pixel Roamer

**English** | [简体中文](README.zh-CN.md)

A pocket 3D globe internet radio for **M5Stack Cardputer ADV** (ESP32-S3, no PSRAM, `240×135`).

> **Latest packaged firmware: [`v0.26`](https://github.com/ebrieta/pixel-roamer/releases/tag/v0.26)** · App-only image: `firmware/PixelRoamer-v0.26-Cardputer-Adv.bin` (checksums in `firmware/SHA256SUMS`)

## Highlights

- **3D Day/Night Globe & 4 Themes**: Real-time solar terminator, 1,600 city night-lights in Flash DROM, local city time, zero-flicker 4-bit `M5Canvas`, and `Z`-key theme switching (`CLASSIC` / `NIGHT ORBIT` / `TE MONO` / `PHOSPHOR`).
- **Stutter-Free Audio Engine**: Zero-copy `esp_transport` (Core 0) + 1 MiB MicroSD 3-tier ring buffer (`/sd/roamer.buf`) + Helix MP3/AAC decoding & Q16 adaptive playout (Core 1) + 3-band soft EQ (`FLAT` / `VOICE` / `WARM`) + zero-overhead raw SD recording (`/sd/REC001.MP3`).
- **108 Built-In + 28,495 Global Stations**: Offline 9-bank catalog + instant LAN search, zoom-aware viewport exploration, live ICY track titles, and `SD` offline audio playback.
- **Bedside & Daily Radio UX**: `1`–`9` one-touch NVS presets, `O` sleep timer with 30 s fade-out, `U` low-glare desk clock screensaver, and blind screen-off `[ ]` / `M` volume control.
- **v0.26 Companion Relay**: responsive 3D globe with live dawn and dusk, global station hotspots, browser and Cardputer playback, live buffer telemetry, ICY history, favorites and NVS preset controls.
- **Recording and catalog tools**: one-time or weekly MP3/AAC recordings, waveform playback and clip downloads, and a rate-limited station health audit with firmware-ready seed exports.

## Quick Start

1. **Flash firmware**: Grab `PixelRoamer-v0.26-Cardputer-Adv.bin` from [Releases](https://github.com/ebrieta/pixel-roamer/releases/tag/v0.26) and flash via **M5Launcher** (SD or WebUI OTA). It is an **app-only** image and preserves M5Launcher.
2. **Connect Wi-Fi**: Boot and press `W` to enter your 2.4 GHz SSID and password (saved in NVS).
3. **Optional companion relay** (recommended — see [tools/pve/README.md](tools/pve/README.md)):
   ```sh
   # Docker Compose (includes ffmpeg for HLS/transcoding & /remote)
   cp tools/pve/.env.example tools/pve/.env
   docker compose --env-file tools/pve/.env -f tools/pve/compose.yaml up -d --build

   # Or standalone Python 3 (FFmpeg adds waveforms, HLS and transcoding)
   python3 tools/preview_server.py --bind 0.0.0.0 --port 8767 --relay-buffer-kb 1024
   ```
   Put one line `http://<relay-ip>:8767` into `/relay.txt` (strict 8.3 name) on the Cardputer MicroSD card and reboot.
   Open `http://<relay-ip>:8767/remote` on the LAN. Build the v0.26 source below for device-side preset management, theme synchronization and buffer telemetry.

## Controls

| Key | Action | Key | Action |
| :--- | :--- | :--- | :--- |
| `,` `/` `;` `.` | Pan globe / navigate | `+` / `-` | Zoom (`1X`–`27X`) & split city |
| `Enter` | Tune locked beacon / item | `Space` | Play / Stop |
| `N` / `P` | Preview next / prev station | `X` | Random global teleport |
| `C` / `S` | Channel & SD browser / Search | `B` / `V` | Rescan area / next page (`Shift+V` prev) |
| `[` / `]` / `M` | Volume / Mute (works screen-off) | `F` / `K` | Favorite / toggle Favorites bank |
| `1`–`9` | Recall preset (`Shift+1`–`9` save) | `E` / `J` | Cycle EQ / Record to MicroSD |
| `O` / `U` | Sleep timer / Desk clock | `Z` / `G` | Switch theme / Globe & Sky view |
| `R` / `Q` | Relay / Direct · Eco / Std | `H` / `D` / `W` | Help / Diagnostics / Wi-Fi (`Tab` back) |

## Build & Test

Packaged ESP32-S3 image (`v0.26`): **RAM** `203,112 / 327,680 B` (`62.0%`) · **Flash** `1,450,013 / 3,342,336 B` (`43.4%`).

```sh
# Host regression suite
python3 tools/run_tests.py --ubsan

# Build ESP32-S3 firmware (PlatformIO with Python 3.9–3.12 venv)
pio run -e cardputer_adv_net
python3 tools/check_network_build.py --report v0.26/network-config.json

# Offline browser acceptance with Chrome, Node 22+ and FFmpeg
node tools/check_remote_chrome.mjs
```

Run `python3 tools/audit_catalog.py` to check the bundled and global catalogs. Open `/audit` on the relay to browse the report. See [STATIONS.md](STATIONS.md) for rate controls and firmware exports.

## Docs

[PVE & Docker Relay Guide](tools/pve/README.md) · [AUDIO.md](AUDIO.md) · [STATIONS.md](STATIONS.md) · [THIRD_PARTY.md](THIRD_PARTY.md)
