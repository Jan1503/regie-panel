# Regie

**A 10.1" touch panel that directs the house: the LED wall, music, cameras, lights and the front door.**
It is the control room for [verpixeld](https://github.com/Jan1503/verpixeld), on an ESP32-P4.

![The radio page](docs/img/radio.png)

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
- It is also a sound output: [PixTone](https://github.com/Jan1503/pixtone) audio over UDP, with a jitter buffer for Wi-Fi.
- The screensaver shows the wall picture, the cover with a spectrum, or a clock.

Home, the door and the alarms need a verpixeld with `/api/panel/home`.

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

On the first start, join a Wi-Fi under More. verpixeld finds the panel by its `/status` on port 5000
(`"kind":"verpixeld-audio"`, `"board":"p4"`) and tells it its own address.

`firmware/tools/devcon.py` takes screenshots and taps over the USB port, for work on the UI without a finger.

## Third-party parts

`firmware/components/espressif__esp_hosted` is Espressif's ESP-Hosted 2.12.13 (Apache-2.0) with one local change, see its
`LOCAL_PATCH.md`; `firmware/main/c5` holds the matching C5 image. The fonts are Montserrat (SIL Open Font License 1.1).
Regie itself is under the [GPL-3.0](LICENSE).
