# RainMaker Matter Controller on M5Stack M5Tab

Touchscreen Matter controller for M5Stack Tab5 (`esp32p4` host with `esp32c6` slave).

Supported endpoint classes:

- Light and switch: OnOff status and toggle.
- Robot vacuum cleaner: Start/stop via `RvcRunMode.ChangeToMode` using `Cleaning`/`Idle` mode tags; Go Home via `RvcOperationalState.GoHome`.
- Door lock: lock-state view only, with a banner on state change.
- Sensors: occupancy, temperature, and relative humidity display.

## Prerequisites

```bash
❯ idf.py --version
ESP-IDF v5.5.3
```

## Build

```bash
idf.py set-target esp32p4
idf.py bmgr -b m5stack_tab5
idf.py build
```
