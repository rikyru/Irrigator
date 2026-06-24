# Irrigator 🌱💧

Native **ESP-IDF Zigbee** firmware for an **ESP32-C6** that drives a small
two-pump irrigation system with two ultrasonic tank-level sensors.

It is a port of an existing **ESPHome** project (WiFi-based) to a native
**Zigbee Router**, so the device joins the home Zigbee mesh directly
(via Zigbee2MQTT) with no WiFi or Home Assistant dependency.

---

## Features

- **2 pumps** controlled over Zigbee (On/Off cluster) — appear as switches in Z2M.
- **Pump safety auto-off**: a pump running continuously for **30 minutes** is
  forced off automatically.
- **Network-loss safety**: if the device leaves the Zigbee network, both pumps
  are forced off (the Zigbee equivalent of the original "WiFi drop ⇒ pumps off").
- **2 ultrasonic tank sensors** (HC-SR04):
  - Tank 1 → water volume in **liters** (computed from tank geometry).
  - Tank 2 → measured **distance** in meters.
- **Configurable reporting interval** (5–900 s, default 30 s) exposed as a
  writable Zigbee attribute; Tank 1 readings are averaged over the interval.
- **Over-the-air firmware updates over Zigbee** (OTA Upgrade cluster, served by
  Zigbee2MQTT) — no cable needed after the first flash.
- External antenna selector configured before any radio activity.

---

## Hardware

- **MCU**: ESP32-C6 (board `esp32-c6-devkitc-1`) — **≥4 MB flash required** (for
  the dual-slot OTA layout).
- **Boot button**: GPIO9 — hold **3 s** to force a fresh Zigbee pairing.

### Pin mapping

| Function            | GPIO | Notes                                   |
| ------------------- | ---- | --------------------------------------- |
| Pump 1              | 19   | relay/MOSFET, OFF on boot               |
| Pump 2              | 20   | relay/MOSFET, OFF on boot               |
| Tank 1 — TRIG / ECHO| 23 / 22 | HC-SR04 #1                            |
| Tank 2 — TRIG / ECHO| 17 / 16 | HC-SR04 #2                            |
| RF enable           | 3    | drive **LOW** to enable antenna selector|
| Antenna select      | 14   | **HIGH** = external, LOW = onboard      |
| Boot button         | 9    | active low, hold 3 s to re-pair         |

### Tank 1 geometry / volume

Sensor mounted at the top of the tank; square base, internal side 35 cm:

```
height_max = 0.535 m            (sensor height)
side       = 35 cm              (square base)
distance   = sensor reading (m)
level_cm   = max((height_max - distance) * 100, 0)
liters     = (side * side * level_cm) / 1000
```

---

## Zigbee endpoints

| EP | Device  | Clusters                                                        |
| -- | ------- | -------------------------------------------------------------- |
| 10 | Pump 1  | Basic + On/Off (server) + **OTA Upgrade** (client) + Identity   |
| 11 | Pump 2  | Basic + On/Off (server)                                         |
| 12 | Tank 1  | Basic + Analog Input (liters) + Analog Output (report interval) |
| 13 | Tank 2  | Basic + Analog Input (distance, m)                              |

- Profile: `ESP_ZB_AF_HA_PROFILE_ID`
- Basic cluster identity: manufacturer `rikyru`, model `ESP32-C6_irrigator`

---

## Build & flash

Requires [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) **5.5+**.

```bash
idf.py set-target esp32c6      # first time only
idf.py build
```

Because the partition layout changed from a typical single-app project, do a
full erase on the **first** flash:

```bash
idf.py -p /dev/tty.usbmodem1101 erase-flash
idf.py -p /dev/tty.usbmodem1101 flash monitor
```

> ⚠️ When you change `sdkconfig.defaults` or `partitions.csv`, run
> `idf.py fullclean` before rebuilding (the ZBOSS library gets re-linked).

### Critical config

- `sdkconfig.defaults` **must** keep `CONFIG_ZB_ZCZR=y` (Router/Coordinator
  variant). With `CONFIG_ZB_ZED=y` the router role triggers a `zb_assert`
  crash loop (`Unknown device type!`).
- `CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y` is required for the OTA partition table.

### Partition table (4 MB, dual-slot OTA)

```
nvs        data nvs     0x9000   0x6000
phy_init   data phy     0xf000   0x1000
otadata    data ota     0x10000  0x2000
ota_0      app  ota_0   0x20000  0x180000
ota_1      app  ota_1   0x1A0000 0x180000
zb_storage data fat     0x320000 0x4000
zb_fct     data fat     0x324000 0x400
```

---

## Pairing

On a factory-new boot the device runs 60 s of network steering — pair it from
Zigbee2MQTT (enable "permit join"). On reboot it rejoins with stored
credentials. Hold the boot button for 3 s to force a fresh steering.

### Zigbee2MQTT exposure

Pumps are auto-detected. The tank Analog Input/Output values may need an
**external converter** so Z2M exposes them with friendly names/units and
configures reporting. If you re-flash with new endpoints, **re-interview** the
device in Z2M so it discovers EP 12/13.

---

## OTA updates (over Zigbee)

After the first cable flash, firmware can be updated wirelessly through the
Zigbee **OTA Upgrade** cluster served by Zigbee2MQTT — ESPHome OTA cannot be
used (incompatible partition table/bootloader).

1. Build the firmware.
2. Generate an `.ota` file from the `.bin` (esp-zigbee image builder / `zigpy`),
   matching the firmware identity:
   - manufacturer `0x131B`, image type `0x1011`, and a **bumped** file version.
3. Place it in Zigbee2MQTT's OTA index and trigger the update from Z2M.

> **Always bump `OTA_FILE_VERSION`** (in `main/esp_zb_irrigator.h`) per release,
> otherwise the client rejects the image as "not newer".

---

## Project layout

```
Irrigator/
├── CMakeLists.txt
├── partitions.csv                 # dual-slot OTA + Zigbee NVS partitions
├── sdkconfig.defaults             # ZB_ZCZR, 4 MB flash, mbedTLS knobs
└── main/
    ├── idf_component.yml          # esp-zigbee-lib / esp-zboss-lib 1.0.9
    ├── esp_zb_irrigator.{c,h}     # app_main, Zigbee task, signal/action/OTA handlers
    ├── pump_driver.{c,h}          # 2-pump GPIO control + 30-min safety timer
    └── ultrasonic.{c,h}           # HC-SR04 trigger/echo → meters (or NaN)
```

---

## License

Personal / hobby project. Use at your own risk — it switches mains-driven
pumps; wire and fuse accordingly.
