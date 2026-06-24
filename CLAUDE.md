# Irrigator — Project Memory

> **Read this first** when resuming work in this folder. It is the durable
> context for the Claude session, since memory in `~/.claude/...` is keyed
> by working directory and a fresh session here starts cold.

## What this is

Native **ESP-IDF Zigbee** port of an existing **ESPHome** project
(`irrigator.yaml`) onto an **ESP32-C6**. The original ESPHome version is
WiFi-based; we are rebuilding it as a **Zigbee Router** so the device
participates in the home mesh (no WiFi/HA dependency, joins
Zigbee2MQTT directly).

The starting structure was copied from the sibling project
`/Users/riccardo/Progetti/ZCommand` (a working ZB router relay) on
2026-06-24.

## Hardware

- **MCU**: ESP32-C6 (board `esp32-c6-devkitc-1`, variant `esp32c6`)
- **Boot button**: GPIO9 (active low, pulled up internally) — hold 3 s to re-pair
- **Antenna selector** (carried over from ESPHome yaml):
  - GPIO3 (`rf_enable`) — drive LOW to enable the external selector
  - GPIO14 (`antenna`) — HIGH = external antenna, LOW = onboard

### Pumps (digital out)
| Pump | GPIO | Notes |
| ---- | ---- | ----- |
| 1    | 19   | relay/MOSFET, default OFF on boot |
| 2    | 20   | relay/MOSFET, default OFF on boot |

### Ultrasonic tank sensors (HC-SR04)
| Tank | TRIG | ECHO | Geometry (yaml) |
| ---- | ---- | ---- | --------------- |
| 1    | 23   | 22   | sensor at 53.5 cm, square base 35×35 cm internal |
| 2    | 17   | 16   | geometry not specified yet |

`tank1` liters formula (from yaml):
```
height_max = 0.535 m
side       = 35 cm  (square base)
distance   = sensor reading (m)
level_cm   = max((height_max - distance) * 100, 0)
liters     = (side * side * level_cm) / 1000
```

## Safety / behavior rules (from ESPHome yaml — must be preserved)

1. **Pump auto-OFF after 30 min of continuous ON** — implemented in
   `pump_driver_tick()`, ticked at 1 Hz by `housekeeping_task`.
2. **WiFi watchdog**: in the ESPHome version, if WiFi drops both pumps
   are forced off. **Equivalent in Zigbee = lost-parent / no network**.
   ✅ Implemented — `ESP_ZB_ZDO_SIGNAL_LEAVE` in the signal handler calls
   `pump_driver_all_off()`. (Could later also hook
   `NLME_STATUS_INDICATION` for finer-grained loss detection.)
3. **Configurable reporting interval** for tank sensors (yaml: 5–900 s,
   default 30 s). ✅ Implemented — exposed as an **Analog Output** cluster
   on EP 12 (tank1). Writes are clamped to 5–900 s into `update_interval_s`,
   which drives the publish cadence in `housekeeping_task`.
4. Antenna selector must be configured **before** any radio activity
   (done in `configure_static_gpios()` called from `app_main`).

## Zigbee endpoint plan

| EP | Device | Cluster(s) | State |
| -- | ------ | ---------- | ----- |
| 10 | Pump 1 | Basic + On/Off (server) | ✅ implemented |
| 11 | Pump 2 | Basic + On/Off (server) | ✅ implemented |
| 12 | Tank 1 | Basic + Analog Input (liters) + Analog Output (interval) | ✅ implemented |
| 13 | Tank 2 | Basic + Analog Input (distance, m) | ✅ implemented |

The genOta (OTA Upgrade) **client** cluster is attached to EP 10 (pump1),
not a separate endpoint.

Profile: `ESP_ZB_AF_HA_PROFILE_ID`
Device id for pumps: `ESP_ZB_HA_ON_OFF_OUTPUT_DEVICE_ID`
Device id for tanks: `ESP_ZB_HA_SIMPLE_SENSOR_DEVICE_ID`

Tank Analog Input present-value: tank1 = averaged liters, tank2 = raw
distance (m). The interval Analog Output present-value is seconds.

## OTA (Zigbee firmware update via Z2M)

Wireless updates use the **Zigbee OTA Upgrade cluster** (the `app_update`
`esp_ota_*` APIs under the hood), NOT ESPHome OTA — ESPHome OTA can't
change the partition table/bootloader and the layouts are incompatible.

- OTA client cluster on EP 10; blocks handled in `zb_ota_value_handler()`
  → written to the inactive OTA slot, then `esp_ota_set_boot_partition()`
  + reboot. Pumps are forced OFF before the reboot.
- Identity that must match the generated `.ota` file (see
  `esp_zb_irrigator.h`): `OTA_MANUFACTURER 0x131B`,
  `OTA_IMAGE_TYPE 0x1011`, `OTA_FILE_VERSION`. **Bump `OTA_FILE_VERSION`
  every release** or the client won't accept the image.
- Generate the `.ota` from the built `.bin` with the esp-zigbee tool, e.g.:
  `python managed_components/espressif__esp-zigbee-lib/.../image_builder_tool.py`
  (or `zigpy ota`), then drop it in Z2M's OTA index. Confirm exact tool
  path at build time.

**Requires the dual-slot partition table** (`ota_0`/`ota_1`/`otadata`)
and `CONFIG_ESPTOOLPY_FLASHSIZE_4MB` — see below.

## Critical config — do not regress

**`sdkconfig.defaults` MUST contain `CONFIG_ZB_ZCZR=y`, not
`CONFIG_ZB_ZED=y`.** The ZBOSS library is compiled in two variants
(ED vs ZC/ZR). With `ZB_ZED` set, runtime `DEVICE_TYPE_ROUTER` causes
`zb_assert` → crash loop with log `Unknown device type!`. This was the
exact bug that bit us in the sibling project ZCommand. If you see that
error: check `grep ZB_Z sdkconfig`.

When changing this config you need `idf.py fullclean` before
`idf.py build` (libraries get re-linked).

**Partition table is now dual-slot OTA** (`partitions.csv`:
`otadata` + `ota_0` + `ota_1` + `zb_storage` + `zb_fct`) and
`sdkconfig.defaults` sets `CONFIG_ESPTOOLPY_FLASHSIZE_4MB`. The app no
longer has a `factory` partition — the bootloader boots `ota_0`. This
requires a board with **≥4 MB flash** (C6-DevKitC-1 is 4/8 MB, fine).
Because the partition layout changed, the first serial flash after this
change must `idf.py erase-flash` first.

## File layout

```
Irrigator/
├── CMakeLists.txt                  # project entry
├── CLAUDE.md                       # this file
├── partitions.csv                  # NVS + factory + zb_storage + zb_fct
├── sdkconfig.defaults              # ZB_ZCZR=y, mbedtls knobs, custom partitions
├── .vscode/                        # IDE config (copied from ZCommand)
└── main/
    ├── CMakeLists.txt
    ├── idf_component.yml           # esp-zigbee-lib 1.0.9, esp-zboss-lib 1.0.9
    ├── esp_zb_irrigator.h          # pin mapping, EP ids, ZR_CONFIG macro
    ├── esp_zb_irrigator.c          # app_main, Zigbee task, signal/action handlers
    ├── pump_driver.{h,c}           # 2-pump GPIO control + 30 min safety timer
    └── ultrasonic.{h,c}            # HC-SR04 trigger/echo, returns meters or NaN
```

## Build / flash

```bash
idf.py set-target esp32c6        # first time only
idf.py fullclean                 # required when sdkconfig changes
idf.py -p /dev/tty.usbmodem1101 flash monitor
```

On first boot (factory new) the device goes into 60 s network steering;
pair via Z2M. On reboot it rejoins via stored credentials. Hold the
boot button 3 s to force a fresh steering.

## Open TODO (next session)

All five original TODOs are now implemented in code (✅):

1. ~~Tank endpoints (EP 12, 13)~~ — done; Analog Input on both.
2. ~~Reporting interval attribute~~ — done; Analog Output on EP 12,
   averaging tank1 over the interval (`tank1_sum / tank1_count`).
3. ~~Network-loss safety~~ — done; `ESP_ZB_ZDO_SIGNAL_LEAVE` →
   `pump_driver_all_off()`.
4. ~~Tank1 liters publish~~ — done; formula in `tank1_liters()`,
   published on the configured interval.
5. ~~Manufacturer / model string~~ — done; `rikyru` /
   `ESP32-C6_irrigator` via `create_basic_cluster()`.

**Still to do / verify:**
- ✅ **Builds clean** on ESP-IDF 5.5.2 (image ~749 KB, fits the 1.5 MB
  OTA slot). Not yet flashed/runtime-tested on hardware.
- **CMake REQUIRES** — `main/CMakeLists.txt` now lists components
  explicitly (`app_update esp_timer driver nvs_flash` + the two zigbee
  libs). `main` only auto-requires everything when REQUIRES is empty,
  so don't add a new `#include` without adding its component here.
- **Z2M exposure** — confirm tank Analog Input/Output and genOta show up
  correctly in Z2M; may need an external converter for names/units.
- **OTA `.ota` file** — generate it and wire it into Z2M's OTA index;
  bump `OTA_FILE_VERSION` per release.
- **Initial git commit** — repo is still entirely untracked.

## Reference: ESPHome source

The original `irrigator.yaml` is the spec — when behaviour is unclear,
read it. It is NOT in this repo (lives wherever the user keeps the
ESPHome project). Key sections to consult:
- `interval: 1s` — safety + averaging loop
- `globals` — `pump1_on_ms`, `pump2_on_ms`, `tank1_sum`, `tank1_count`
- `number: update_int` — the configurable interval
- `sensor: tank1_liters` lambda — the volume formula
