# Board and bring-up notes

The hardware facts below were checked on the real board. The plan, the first test UI and the milestones are from
the bring-up on 2026-12-04, when this was still `verpixeld_audio_p4` in the
[verpixeld-audio](https://github.com/Jan1503/verpixeld-audio) repository; the firmware has moved on since (see the
[README](../README.md)). Lane rate is 1000 Mbps now, and the C5 runs esp_hosted 2.12.13.

## Why the screen flashed (2026-12-07)

ESP-IDF's DPI driver starts every picture from the DMA's "done" interrupt, which has to run within the vertical
blank (about 0.48 ms). Cache syncs of big pictures (JPEG decoder, PPA) keep interrupts off for longer. Then a whole
picture was missing (up to 14 ms late, measured with live cameras), without any underrun or DSI error in the log.
`display.c` now runs the panel's DMA as a ring of 8 items that the hardware walks by itself; the interrupt only
refills it and may be about 100 ms late. `diag.c` logs "panel DMA ran dry" if that is ever not enough.

## Hardware

Waveshare **ESP32-P4-NANO-WIFI6-DB-KIT-D** (SKU 35559). Checked on the real board on 2026-12-04 (boot log,
I2C scan, esptool). Pins come from Waveshare's hardware guide and BSP in
[waveshareteam/ESP32-P4-NANO-WIFI6-DB](https://github.com/waveshareteam/ESP32-P4-NANO-WIFI6-DB)
(`docs/en/hw-reference/user-guide.md`, `components/esp32_p4_nano_wifi6_db`). The Waveshare wiki sits behind a
Cloudflare check; the GitHub repo has the same content.

| Part | Detail (verified) |
| --- | --- |
| SoC | ESP32-P4NRW32X **rev v3.2**, 400 MHz, **32 MB PSRAM** (the Waveshare guide says 16 MB; the boot log says 32), 16 MB flash (GD) |
| Radio | ESP32-C5-MINI-1U over 4-bit SDIO (esp_hosted). Waveshare's C5 slave image: `firmware/ESP32-C5/esp32-c5-slave-260623.bin` |
| Ethernet | IP101GRI, PHY address 1, RMII with 50 MHz REF_CLK from the PHY, PoE module in the kit |
| Display | 10.1-DSI-TOUCH-A: JD9365 (LCD ID `93 65 04`), 800×1280 portrait, 2 DSI lanes at 1500 Mbps. LCD reset not wired |
| Backlight | controller on I2C 0x45, register 0x96 = brightness 0..255 |
| Touch | GT911 driver at 0x5D (chip reports ID "927"). Reset and INT not wired: polled over I2C |
| Audio | ES8311 at 0x18 (I2S slave, MCLK 256 fs), speaker amplifier enabled by GPIO53 (high) |
| USB-C | CH343 USB-UART bridge (VID 1A86 PID 55D3) on UART0 = GPIO37/38: flashing and logs. Not the P4's USB-Serial/JTAG |
| Buttons | BOOT (GPIO35, shared with RMII TXD1), RESET |

**The panel needs its own 5 V.** The 15-pin DSI ribbon alone does not power the panel's logic, backlight and
touch. Without the panel's power cable, the I2C scan only shows 0x18, and the DSI read of the panel ID times
out. With the cable connected, 0x45 and 0x5D appear.

### Pins

| Function | GPIO |
| --- | --- |
| I2C (shared: ES8311, GT911, backlight, camera SCCB) | SDA 7, SCL 8 |
| I2S to ES8311 | MCLK 13, BCLK 12, WS 10, DOUT 9, DIN 11; amp enable 53 |
| Ethernet RMII | CRS_DV 28, RXD0 29, RXD1 30, TXD0 34, TXD1 35, TX_EN 49, REF_CLK 50 (in); MDC 31, MDIO 52, PHY reset 51 |
| C5 SDIO | CLK 18, CMD 19, D0–D3 14–17; C5 enable 54; C5 IO2 = GPIO6 |
| microSD | CLK 43, CMD 44, D0–D3 39–42; power 45 (active low), IO voltage from LDO4 |
| DSI PHY power | on-chip LDO3, 2500 mV |
| UART0 (USB-C) | TX 37, RX 38 |
| **Free** on the headers | 2–5, 20–27 (24–27 also USB 1.1), 32, 33, 36, 46–48. GPIO0/1 only after removing R32/R36 (32 kHz crystal) |

The WM8960 option needs I2S (BCLK, WS, DOUT, DIN, MCLK in) on free pins, for example 20–23 + 46 (to check when
wiring it).

## Goals

1. **Wi-Fi first.** 5 GHz is the normal case. Ethernet with PoE is the fallback.
2. Same behaviour as the reTerminal: clean sound in sync with the wall, a fluid full-size wall picture in the
   screensaver, the same menu.
3. A full touch menu, including Wi-Fi scan and connect.
4. Optional stereo through the existing SeenGreat WM8960 (wired, not stacked).

## What already exists (host and protocol)

Built for the reTerminal; the P4 uses it as is.

| Piece | State | Where |
| --- | --- | --- |
| Several panels at once | done: verpixeld keeps a panel list, each with its own "Sound" switch; an offline panel no longer slows the others | `PixToneOutputService`, `PixTone:Panels` |
| JPEG wall picture `VJPG` | done: full panel resolution, quality 75, sent to UDP port `pic` (7780) when `/status` has `"jpg":1` | see format below |
| Long list names `VLSX` | done: 96-byte names, 12 per packet | favorites, layouts |
| Host web address `VAPI` | done: verpixeld tells the panels its URL (learnt from browser requests) | panels use the verpixeld API with it |
| Default layout marker | done: `VLST` byte 10 | WALL page |
| Panel brightness share | done: `VSET` byte 13 | |
| Board latency | done: `/status` reports `"lat"` (current jitter target in ms) | host does not use it yet |
| Read-ahead on the host | done: 4 s, so bursty sources (YouTube) do not stutter on the panels | `PixToneSender` |

**`VJPG` format:** `'VJPG'`, frame u8, index u8, count u8, pad u8, width u16, height u16, total bytes u32, then
up to 1400 bytes of the file. Piece *i* starts at *i* × 1400. A frame missing a piece is dropped; the next
one comes 33 ms later. On reTerminal Wi-Fi this gives about 27 fps, on LAN 30 fps. On the P4 the hardware
JPEG decoder takes it, PPA scales and rotates.

## Wi-Fi audio: what the reTerminal taught us

| Topic | Pico boards | reTerminal (done) | P4 |
| --- | --- | --- | --- |
| Wi-Fi power save | n/a (LAN) | off; it was the main cause of dropouts | `WIFI_PS_NONE` always |
| Jitter buffer | fixed 85 ms + 85 ms DMA | adaptive: starts at 65 ms, +30 ms per underrun up to 300 ms; underruns in the first 3 s do not count | same algorithm, ring in PSRAM (port `AudioPlayer.cs`) |
| Late packets | played late | dropped when > 50 ms behind, so the delay cannot grow | same |
| Lost / reordered packets | appended in arrival order | placed by arrival | place by `sampleIndex`, conceal a gap with a short fade |
| Clock drift | ring slowly over/underruns | drop or repeat one sample | same, or a small resampler |
| Reported latency | none | `"lat"` in `/status` | same |

The reTerminal measured jitter up to 144 ms on a busy 2.4 GHz access point; 5 GHz with the C5 should do better.

## Still to do in PixTone and verpixeld

Backwards compatible: old boards ignore unknown magics and fields.

- **Latency alignment (`VLAT`, shared with the ESP32 speaker plan):** verpixeld takes the largest `lat` of the
  sound panels for A/V sync and tells the faster boards the target, so several boards in one room play together.
- **Screen class in `/status`:** `"screen"` = 0 (speaker), small text screen, or full screen, so verpixeld
  only sends what a board can show. The P4 sends `"jpg":1` plus its size.
- **Feedback with lost packets:** the board counts gaps by `sampleIndex`; `PixToneSender` could raise its
  read-ahead or warn in the web UI.
- **Stable address:** DHCP reservation, or mDNS (`audio-xxxxxx.local`), so switching between Wi-Fi and Ethernet
  keeps the panel in verpixeld's list.

## Menu

The reTerminal menu is a web page served by the Linux panel service, shown in Chromium. The P4 has no browser,
so the menu is **LVGL 9**, built after the same pages. It talks to verpixeld directly through the address from
`VAPI` (HTTPS with the self-signed certificate: skip verification, as the reTerminal does).

| Page | Content | Data |
| --- | --- | --- |
| PLAY | cover in high resolution, title, time, transport, volume, Shuffle/Repeat, Remember with feedback, audio track choice, what plays next | PixTone + `/api/media/status`, `/api/media/current-thumbnail` |
| FAVS | cards with picture and name, the playing one marked | `/api/favorites` (thumbnails as JPEG) |
| RADIO | genres A–Z, search, stations with logo | verpixeld radio API |
| MUSIC | search songs / music videos, queue, "Video on wall" switch any time, Heard (grouped by station), Remembered | `/api/music/*`, `/api/songs` |
| LIBRARY | folders with covers (Jellyfin `folder.jpg`/`logo.png` first), film titles from `.nfo` | `/api/media/cover` |
| WALL | layouts with the default marked, wall on/off, visualizer, brightness | PixTone lists |
| CAMS | camera grid with stills, tap for live view | go2rtc `/api/frame.jpeg`, `/api/stream.mjpeg` (hardware JPEG decoder) |
| MORE | Wi-Fi, Ethernet, audio (output, buffer, stats), display, sleep timer, alarm, weather, system, OTA | local + open-meteo |

UI rules learnt on the 3.5" and the reTerminal:
- The tap that ends the screensaver is swallowed; it must not press what lies under it.
- A tap on the cover opens the screensaver; the screensaver shows the spectrum.
- Long names scroll (marquee) instead of being cut.
- No horizontal scrolling anywhere; lists scroll with the finger.

**Decision before the menu:** the music queue and the weather live in the Linux panel service today
(`MusicQueue.cs`, `WeatherService.cs`). For the P4, and for an Android tablet that only runs a browser, they
should move into **verpixeld** (one queue for all panels, `/api/music/queue`). Then the P4 only shows it.

## Firmware stack

- **ESP-IDF 5.5.6**, its own project at `firmware/`. It is not an Arduino sketch.
- Wi-Fi: `esp_wifi_remote` + `esp_hosted` over SDIO to the C5, power save off.
- Ethernet: `esp_eth` on the internal EMAC. Both interfaces may be up; the route prefers Ethernet when a cable has link.
- UI: LVGL 9 through `esp_lvgl_port`, DSI via the Waveshare BSP, rotation via PPA (hardware).
- Pictures: hardware JPEG decoder for the wall picture, covers, favorites and cameras.
- Audio: I2S DMA to the onboard codec (downmix L+R to mono) or to the WM8960 (I2S slave; the codec is master with
  its own 24.576 MHz oscillator, as on the Pico).
- Spectrum: 28 bands from the played PCM (as `Spectrum.cs`), sent to the host as `VSPC` for the wall visualizer.
- Settings in NVS. No flash writes while audio is playing.
- OTA over the web page on port 5000 (`curl -H "Expect:" --data-binary @fw.bin http://<ip>:5000/update`).

## Bring-up (2026-12-04)

Toolchain: **ESP-IDF v5.5.6** in `C:\Espressif\esp-idf-v5.5.6`, tools in `C:\Espressif\tools`. Run `install.ps1` from
PowerShell, not Git Bash (it refuses MSYS). IDF 5.5.6 targets P4 rev ≥ v3.1 by default, which fits this chip.

Project `firmware/`. It does not use Waveshare's BSP (that one is not on the registry and pulls in the
camera and USB as well). It takes only single components from the registry and keeps its own pin table in
`main/board.h`:

| Component | Version (lock) | Why |
| --- | --- | --- |
| `waveshare/esp_lcd_jd9365` | 2.0.0 | panel init sequence for the 10.1" |
| `espressif/esp_lcd_touch_gt911` | 1.2.2 | touch |
| `espressif/esp_codec_dev` | 1.5.11 | ES8311 |
| `espressif/esp_lvgl_port` + `lvgl/lvgl` | 2.9.2 + 9.6.0 | UI |
| `espressif/esp_wifi_remote` + `espressif/esp_hosted` | 1.6.5 + **~2.12.9** | Wi-Fi through the C5 |

| File | What it does |
| --- | --- |
| `board.c` | I2C bus, logs the devices found (expected: `0x18 0x45 0x5D`) |
| `display.c` | LDO3 → DSI bus → JD9365 (one portrait RGB565 frame buffer), LVGL in landscape 1280×800 with two partial buffers, the PPA rotates each area into the frame buffer; 180° flip in NVS; backlight over I2C |
| `touch.c` | GT911 at 0x5D or 0x14 as LVGL pointer (polled, INT not wired); points turned into landscape by `display_touch_map()` |
| `audio.c` | I2S1 48 kHz 16-bit stereo, ES8311 via esp_codec_dev, PA on GPIO53; tones through a queue and its own task |
| `wifi.c` | esp_wifi over esp_hosted (SDIO 4-bit, 40 MHz), power save off, scan, connect, credentials in NVS (`wifi` namespace), reconnect |
| `net.c` | EMAC + IP101 with DHCP (not tested yet: no cable) |
| `ui.c` | LVGL 9 UI, landscape, tab bar on the left: TEST, WLAN, INFO |
| `devcon.c` | developer console on the USB-C serial port (see below) |

**UI** (English labels: the built-in Montserrat fonts have no umlauts):
- Header: title, Wi-Fi IP, Ethernet IP.
- TEST: eight colour bars (each plays a note of the C major scale and clears the trail), four gradients, a touch
  field that draws a trail and shows the coordinates, volume slider.
- WLAN: status (state, network, IP, RSSI, band and channel, C5 firmware), Scan, Forget network, list of networks
  (strongest AP per SSID, band, channel). Tap a network → password dialog with on-screen keyboard and
  "Show password" → Connect. New credentials are saved only after an IP arrives; three failed attempts end
  in "failed: wrong password?" (low tone). A saved network is joined at boot and retried forever.
  Rising two-note chime when connected.
- INFO: board, chip, PSRAM and internal RAM (free and lowest), display, audio, Wi-Fi, Ethernet, uptime; switch
  "Turn 180°" for the other landscape position (saved in NVS `ui`/`flip`, takes effect at once).
- No sideways swipe between tabs (plan rule: no horizontal scrolling).

**Landscape.** The panel is portrait 800×1280 and cannot swap x/y itself (`swap_xy not supported`). LVGL renders
the UI at 1280×800 into two partial buffers (1280×160, PSRAM). The flush callback has the PPA (SRM, blocking)
rotate each area straight into the panel's single DPI frame buffer: normal 90° (panel `px = y`, `py = 1279 − x`),
flipped 270° (`px = 799 − y`, `py = x`). Touch uses the inverse mapping through the GT911 driver's
`process_coordinates` hook. esp_lvgl_port's own rotation is not used, because it cannot be combined with tear-free
direct mode. Not done yet: waiting for vsync, so large redraws can tear for one frame.

**Wi-Fi via the C5.** The C5 runs Waveshare's slave firmware with **esp_hosted 2.12.9**. The newest host
(3.1.0) links and scans too, but logs "major version mismatch – OTA coprocessor from host". So the host is
pinned to `~2.12.9` instead of updating the C5. Two settings matter (`sdkconfig.defaults`):
`CONFIG_SLAVE_IDF_TARGET_ESP32C5=y` (without it esp_hosted 2.12 expects a C6 and drops the link:
"Identified slave [esp32c5] != Expected [esp32c6]"), and SDIO slot 1 with CLK 18, CMD 19, D0–D3 14–17,
reset 54. The C5 sees 2.4 GHz and 5 GHz networks (channel 128 in the test). A full scan takes about 10 s.
RSSI and channel come from an RPC to the C5 and are cached for 10 s; esp_hosted's per-RPC log lines
(`rpc_core`, `rpc_req`, `rpc_rsp`) are set to WARN.

**Partitions** (`partitions.csv`): nvs 24 KB, otadata, phy, two OTA slots of 6 MB, 3.9 MB storage. The app is
1.3 MB, so the single 1.5 MB app slot of the default table was already 87 % full.

Build and flash (PowerShell):

```powershell
$env:IDF_TOOLS_PATH='C:\Espressif\tools'; . C:\Espressif\esp-idf-v5.5.6\export.ps1
cd firmware
idf.py build
idf.py -p COM8 -b 921600 flash monitor
```

The console is UART0 (`CONFIG_ESP_CONSOLE_UART_DEFAULT`). If it is set to USB-Serial/JTAG, the log stops after
the bootloader, because the USB-C port goes through the CH343 bridge. The log line
`esp_lcd_panel_swap_xy(50): swap_xy is not supported by this panel` comes from esp_lvgl_port and is harmless.

**Developer console** (`main/devcon.c`, PC side `tools/devcon.py`, needs pyserial). It does not reset the board:

```powershell
python tools/devcon.py COM8 snap shot.png 2     # screenshot 640x400 (4 = 320x200), screen + dialogs
python tools/devcon.py COM8 snap fb.png 4 0     # the panel's portrait frame buffer 200x320 (checks the rotation)
python tools/devcon.py COM8 tap 75 436          # virtual finger in UI coordinates (here: WLAN tab)
python tools/devcon.py COM8 drag 300 450 900 600
python tools/devcon.py COM8 heap
```

Screenshots come from `lv_snapshot` and travel as numbered base64 lines; about 1–3 % of the lines arrive
damaged over the serial link and the tool asks for them again (`resend`). Pitfall found on the way: decoding the
base64 as one stream gave pink garbage bands that the panel never showed (dropped characters shift the stream).

**Factory image:** before the first flash, the whole flash was read with
`esptool --chip esp32p4 -p COM8 -b 921600 read_flash 0 0x1000000` into
`firmware/factory-backup/p4-factory-20261204.bin` (not in git). To restore:
`esptool --chip esp32p4 -p COM8 write_flash 0x0 p4-factory-20261204.bin`. Waveshare's factory images are also in
their repo under `firmware/`.

Result:

| Check | Result |
| --- | --- |
| Chip, PSRAM, flash | P4 v3.2, 32 MB PSRAM, 16 MB flash |
| I2C scan | 0x18 ES8311, 0x45 backlight, 0x5D GT911 |
| Display | first test image correct (checked by eye); landscape UI checked by screenshots of the UI and of the portrait frame buffer, both 0° and 180° |
| Touch | coordinates match the picture; LVGL buttons, list, keyboard and the touch field react (virtual and real touch in portrait; landscape so far virtual only) |
| Speaker | chime, 1 kHz and the per-bar notes audible |
| Wi-Fi (C5) | link up (esp_hosted 2.12.9 on both sides), scan finds 2.4 and 5 GHz networks; joined a 5 GHz network (password typed on the panel), rejoins by itself after a reboot (about 12 s after boot) |
| Ethernet | driver starts; link and DHCP not tested (no cable) |
| Memory | internal RAM about 152 KB free (lowest seen 128 KB), PSRAM about 28 MB free |

Still open in milestone 1: Ethernet with a cable; real touch in landscape checked by hand. Then `/status` on
TCP 5000 and PixTone audio (milestone 2).

## Milestones

1. Bring-up: display + touch + LVGL hello; Ethernet DHCP; Wi-Fi via the C5 on 5 GHz.
2. Audio: PixTone → adaptive jitter buffer → I2S → onboard speaker; `/status` with `lat`, `jpg`, `pic`.
3. Screensaver: `VJPG` wall picture at full fps, cover, clock, spectrum.
4. PLAY and WALL pages from PixTone alone (no API needed).
5. Music queue moved into verpixeld; then FAVS, RADIO, MUSIC, LIBRARY over the API.
6. CAMS, MORE (Wi-Fi scan/connect, audio stats, OTA).
7. `VLAT` latency alignment with the other boards; WM8960 option.

## Open decisions

- Mount orientation: decided 2026-12-04, landscape 1280×800; both landscape positions selectable on INFO.
- Is the onboard speaker enough, or is the WM8960 the default output?
- Queue in verpixeld (recommended) or a copy of `MusicQueue` in the P4 firmware.
