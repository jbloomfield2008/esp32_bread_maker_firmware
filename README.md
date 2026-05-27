# BreadMaker Firmware

ESP32 firmware for a custom bread maker controller. It runs the dough
program state machine (pre-mix → mix → rise → mix → rise → bake), drives the
heater, motor and buzzer, shows progress on an SH1106 OLED, and exposes a
web/JSON API plus over-the-air updates.

This is the firmware companion to the web UI:
**https://github.com/jbloomfield2008/esp32_bread_maker**

The built UI assets live in [`data/`](data/) and are served from the ESP32's
SPIFFS flash filesystem.

## Hardware

- ESP32 dev board (`esp32dev`)
- SH1106 128×64 I²C OLED
- Thermistor on `RT1_PIN` (GPIO 36) for oven temperature
- Heater and motor relays/SSRs, a buzzer, and four buttons
  (start / stop / inc / dec)

Pin assignments are in [`include/config.h`](include/config.h).

## Building

This is a [PlatformIO](https://platformio.org/) project.

### 1. Provide your secrets

WiFi and file-editor credentials are kept out of source control. Copy the
template and fill in your own values:

```sh
cp include/secrets.h.example include/secrets.h
```

```c
#define STASSID      "your-wifi-ssid"
#define STAPSK       "your-wifi-password"
#define EDITOR_USER  "admin"
#define EDITOR_PASS  "change-me"
```

`include/secrets.h` is gitignored and will never be committed.

### 2. Set the upload target

`platformio.ini` is configured for **over-the-air (OTA)** uploads and points
at a hardcoded IP:

```ini
upload_protocol = espota
upload_port = 192.168.0.104
```

Change `upload_port` to your board's IP address. For the **very first flash**
(before OTA firmware exists on the board), comment out those two lines and
connect over USB serial instead.

### 3. Build, upload firmware, and upload the web UI

```sh
pio run                      # compile
pio run --target upload      # flash firmware
pio run --target uploadfs    # flash the data/ folder (web UI) to SPIFFS
```

Serial monitor runs at 9600 baud (`pio device monitor`).

## Web API

Once connected, the device serves the UI at `http://<board-ip>/` and exposes:

| Endpoint        | Method | Purpose                                   |
| --------------- | ------ | ----------------------------------------- |
| `/ui/status`    | GET    | Current state, temperature, timers (JSON) |
| `/ui/programs`  | GET    | List of program names                     |
| `/ui/program`   | POST   | Select a program by name                  |
| `/ui/start`     | POST   | Start (optionally a delayed start)        |
| `/ui/pause`     | GET    | Pause the run                             |
| `/ui/stop`      | GET    | Stop and reset to OFF                     |
| `/ui/restart`   | GET    | Restart from the beginning                |
| `/ui/reset`     | GET    | Reload programs from `programs.json`      |
| `/edit`         | —      | Built-in SPIFFS file editor (auth-gated)  |

If WiFi is unavailable the controller still runs fully from the physical
buttons; the web server and OTA are simply skipped.

## Programs

Programs are defined in [`data/programs.json`](data/programs.json). Each entry
has six stages with a duration (minutes) and a target temperature (raw ADC
counts):

```json
{
  "name": "Quick White",
  "times": [2, 5, 10, 5, 35, 40],
  "temps": [3800, 3500, 3500, 3500, 3500, 1500]
}
```

The stages map to: pre-mix, mix #1, rise #1, mix #2, rise #2, bake.
A built-in default ("Quick White") is used if `programs.json` is missing or
fails to parse.
