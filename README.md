# ESP32 KM Switch

ESP32-S3 firmware that acts as a **USB host** for a keyboard/mouse (or a combo receiver) and re-exposes them to computers as a **Bluetooth LE keyboard + mouse**, so switching between computers is done in software instead of re-plugging cables.

## Status

- ESP-IDF project skeleton only: `main/main.c` logs one line.
- Not built yet: ESP-IDF was not installed on the first machine.
- Next steps: install ESP-IDF, build and flash the skeleton, then add USB host HID input and BLE HID output.

## Hardware

**Board:** ESP32-S3 SuperMini (see `Schematic.png`).

Values reported by `esptool` for the board in use:

| Item    | Value                                    |
|---------|------------------------------------------|
| Chip    | ESP32-S3 (QFN56) rev v0.2 → ESP32-S3FH4R2 |
| Flash   | 4 MB embedded, quad, 3.3 V               |
| PSRAM   | 2 MB embedded, quad (currently unused)   |
| Radio   | Wi-Fi + BT 5 **LE only** (no Classic BT) |

### USB host wiring

- The ESP32-S3 has one USB OTG full-speed controller. Its PHY is fixed to **GPIO19 (D−) / GPIO20 (D+)** and **cannot be remapped** to other GPIOs.
- On the SuperMini these pins go straight to the USB-C connector. Connect the keyboard/mouse to the USB-C port through a USB-C → USB-A OTG adapter.
- Bit-banged software USB host on arbitrary pins exists, but it supports low-speed only and is fragile. It is not used here.

### Consequences

- **No USB serial console in host mode.** USB-Serial/JTAG shares the same PHY. For logs, use UART0 (**GPIO43 TX / GPIO44 RX**) with a USB-UART adapter.
- **Reflashing:** unplug the peripheral, hold **BOOT**, press **RESET**, then connect USB-C to the PC.
- **Power:** in host mode the board must supply 5 V on VBUS to the peripheral. Power the board through the **5V** pin.
  - ⚠️ Check this before wiring: the part next to the 5V/GND pads looks like a diode from USB VBUS to 5V. If it is, 5 V fed into the 5V pin will **not** reach the USB-C VBUS, and the peripheral will get no power.
  - Measure continuity between the 5V pin and VBUS in both directions.
  - If it is a diode, bridge it or feed the peripheral 5 V separately.
- **Bluetooth is BLE only.** The device will be a BLE HID (HID-over-GATT) device. This is supported by current Windows, macOS, Linux, Android and iOS.
- **One port:**
  - A single combo receiver (e.g. Logitech Unifying) works directly. It is one USB device with several HID interfaces.
  - A separate keyboard and mouse need a USB hub. ESP-IDF hub support is recent; check that the installed IDF version supports it (`CONFIG_USB_HOST_HUBS_SUPPORTED`).

## Software

**Framework:** ESP-IDF, chosen over Arduino because it has:
- the official USB Host HID driver (`usb_host_hid` component)
- BLE HID device examples

### Install ESP-IDF

Follow the [ESP-IDF get-started guide for ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/). Short version on Linux:

```sh
mkdir -p ~/esp && cd ~/esp
git clone -b <latest-stable-tag> --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3
```

### Build and flash

```sh
tools/build.sh            # compile
tools/build.sh upload     # compile and flash (default port /dev/ttyACM0)
PORT=/dev/ttyACM1 tools/build.sh upload
```

If `idf.py` is not on `PATH`, the script sources `$IDF_PATH/export.sh`. `IDF_PATH` defaults to `~/esp/esp-idf`.

To view logs over USB, run `idf.py -p /dev/ttyACM0 monitor`. This only works until USB host mode is enabled; after that, use UART0.

## Layout

```
CMakeLists.txt        ESP-IDF project file
main/                 application component (main.c)
sdkconfig.defaults    target esp32s3, 4 MB flash
tools/build.sh        build / flash wrapper around idf.py
Schematic.png         SuperMini pinout with OTG/power notes
```
