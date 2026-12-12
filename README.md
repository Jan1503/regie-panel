# Regie

**A 10.1" touch panel that directs the house: the LED wall, music, cameras, lights and the front door.**
It is the control room for [verpixeld](https://github.com/Jan1503/verpixeld), on an ESP32-P4.

![Regie on the wall in its wooden case, playing music](docs/img/wall.jpg)

## What it does

| Page | |
|---|---|
| **Play** | Cover, title, transport, volume, what plays next |
| **Home** | Home Assistant by room: lights, switches, blinds, heating, locks, scenes. Favorites, the front door live with two cameras, all smoke detectors with their battery |
| **Favs, Radio, Music, Library** | Favorites, internet radio (through verpixeld or on the panel itself), music search with a queue, the media share with covers |
| **Wall** | Layouts, live picture of the LED wall, brightness, visualizer |
| **Cams** | Camera stills, tap for live |
| **More** | Wi-Fi, sound, display, sleep timer, alarm, weather, system |

- The doorbell takes over the screen: both cameras, a gong, hold to open. A smoke alarm does too, with room and beeps.
  Both sound at full volume, also when the panel is muted; music pauses for them and goes on at its own volume.
- With several LED walls, the name next to the page title is the wall Regie controls. A tap shows a live picture of
  each to choose another one; layouts, queue, volume and the live picture follow. The sound Regie plays does not: it is
  set in verpixeld, and the name says so when it comes from another wall.
- It is also a sound output: [PixTone](https://github.com/Jan1503/pixtone) audio over UDP, with a jitter buffer for Wi-Fi.
- The screensaver shows the wall picture, the cover with a spectrum, or a clock.

Home, the door and the alarms need a verpixeld with `/api/panel/home`.

## Screens

| | |
|---|---|
| ![Radio: the top stations worldwide](docs/img/radio.png) | ![Home: all smoke detectors with their battery](docs/img/home.png) |
| **Radio**: stations by votes, country and genre, played by verpixeld or by the panel alone | **Home**: rooms from Home Assistant, here all smoke detectors (example names) |
| ![Music: songs heard on the radio and the queue](docs/img/music.png) | ![Studio: paint on the LED wall](docs/img/studio.png) |
| **Music**: search, songs heard on the radio, the queue | **Studio**: paint on the wall with a finger, send a message or an AI picture |
| ![More: alarm clock and sleep timer](docs/img/alarm.png) | ![A smoke alarm takes over the screen](docs/img/smoke.png) |
| **More**: alarm clock with a station and fade-in, sleep timer | **Smoke alarm**: takes over the screen, the room in large letters |

## Hardware

Waveshare ESP32-P4-NANO-WIFI6-DB **KIT-D**: ESP32-P4 (32 MB PSRAM, 16 MB flash), ESP32-C5 for 2.4/5 GHz Wi-Fi, 10.1" DSI
touch 1280×800, ES8311 with a speaker, Ethernet. The display needs its own 5 V cable. Pins, partitions and what was
learnt on the way: [docs/hardware.md](docs/hardware.md).

A laser-cut case of 3 mm wood for the wall, the table and the hand, with its generator: [case/](case/README.md).

## Build and flash

ESP-IDF 5.5.6, from PowerShell:

```powershell
cd firmware
idf.py build
idf.py -p COM8 -b 921600 flash monitor
```

Settings come from `sdkconfig.defaults`; delete `sdkconfig` after changing them. Later updates go over the network:

```
curl -H "Expect:" --data-binary @build/regie.bin http://<panel>:5000/update
```

On the first start, join a Wi-Fi under More. Then add the panel in verpixeld under Settings → Panels: verpixeld finds
it by its `/status` on port 5000 (`"kind":"verpixeld-audio"`, `"board":"p4"`) and tells it its own address. An address
set by hand under More → Servers replaces computer and port only; which wall it is always comes from verpixeld.

`firmware/tools/devcon.py` takes screenshots and taps over the USB port, for work on the UI without a finger.

## Third-party parts

`firmware/components/espressif__esp_hosted` is Espressif's ESP-Hosted 2.12.13 (Apache-2.0) with one local change, see its
`LOCAL_PATCH.md`; `firmware/main/c5` holds the matching C5 image. The fonts are Montserrat (SIL Open Font License 1.1).
Regie itself is under the [GPL-3.0](LICENSE).
