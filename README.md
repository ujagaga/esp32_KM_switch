# ESP32 KM Switch

One USB keyboard + mouse shared between several computers. An ESP32-S3 with an LCD reads them as a **USB host** and sends their input to the selected computer: over **BLE** to up to 3 connected computers, or over **ESP-NOW** to an ESP32-S3 USB dongle plugged into each other computer. Scroll Lock on keyboard or the BOOT button on host ESP32 switches computers.

## Hardware

- **Host:** ESP32-S3-LCD-1.47 (ESP32-S3R8, 16 MB flash, 8 MB PSRAM, ST7789 172x320). Its male USB-A plug connects through a USB-A female-to-female adapter to a USB hub with the keyboard and mouse. The 5 V supply feeds both the hub and the board.
- **Clients:** any ESP32-S3 board as a USB dongle.
- The host and the clients use their USB port for the application, so their logs go to UART0 (GPIO43 TX / GPIO44 RX). To flash: hold BOOT, press RST, connect USB.

I used a USB HUB 2.0 and instead of the USB cable, soldered a female USB-A connector so the ESP32-S3 plugs in directly. Soldered a USB cable power lines to hub so it poweres all connected devices via any 5V source (phone charger).
Alternatively to avoid soldering, you can use an ESP32-S3 with 2 USB-C connectors, a USB-C female to female adapter and a USB-C hub. That would give you a way to power the ESP32-S3 host via programming USB-C connector and use the remaining OTG connector as host for the USB hub. For this you would have to adapt the code depending on whether the ESP32-S3 has an LCD and what is its resolution, but AI does this easilly. I built this project in an evening with Claude code, so adapting to a different hardware should not be a problem.

## Software

ESP-IDF v5.5 (`usb_host_hid`, `esp_tinyusb`, `esp_lvgl_port` from the component registry).

### Install ESP-IDF

Follow the [ESP-IDF get-started guide for ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/). Short version on Linux:

```sh
mkdir -p ~/esp && cd ~/esp
git clone -b <latest-stable-tag> --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3
```

## Firmware

The host forwards keyboard/mouse reports over BLE to the selected one of up to 3 connected computers, or over ESP-NOW to a "client" for each other computer. The clients are ESP32-S3 USB dongles that appear as ordinary USB boot keyboard + mouse, so they work without drivers, also in BIOS/UEFI.

| Folder                    | Board                                   | Role |
|---------------------------|-----------------------------------------|------|
| `firmware/host_usb`       | ESP32-S3-LCD-1.47 (16 MB, ST7789 LCD)   | USB host for a hub with keyboard + mouse; sends to a BLE computer or a client; LCD shows the target |
| `firmware/client_s3_usb`  | any ESP32-S3                            | USB HID dongle |
| `firmware/log_receiver`  | ESP32-S3 SuperMini                      | Prints the host's log (sent over ESP-NOW) on its USB port |
| `firmware/common/km_link` | —                                       | ESP-NOW link shared by all |
| `firmware/common/km_client` | —                                     | client code |
| `firmware/common/ble_hid` | —                                       | BLE HID device of the host |

```sh
tools/build_host_usb.sh [upload]
tools/build_client_s3_usb.sh [upload]
tools/build_log_receiver.sh [upload]
PORT=/dev/ttyACM1 tools/build_host_usb.sh upload   # other port (default /dev/ttyACM0)
```

`upload` does not reset the board: put it in download mode first (hold BOOT, press RST), and press RST after flashing.

- The first build generates `firmware/common/km_link/km_key.h`, a random 16-byte key (git-ignored). Build all devices from the same checkout so they share it.
- Beacons (1 s) carry an HMAC of the key, so only devices with the key are paired. HID data is ESP-NOW-encrypted unicast. Wi-Fi channel 1 fixed.
- Targets: first the computers bonded to the host over BLE, then the clients, each group numbered by address (stable). Bonded computers count even when not connected, so their numbers do not change. The selected target is stored in NVS. While none is selected (first start, or its BLE bond was removed), the first target to come online is selected.
- LCD: number, name and status of the selected target; below it the online targets (selected one framed, up to 4 rows, "no device" if none).
- BOOT short press or Scroll Lock: next online target (Scroll Lock is not forwarded). BOOT held 3 s: forget all BLE bonds and disconnect all BLE computers.
- BLE: any computer can pair and connect ("Just Works", no PIN). Up to 3 stay connected at once; each sees a keyboard + mouse that is silent unless it is selected, so switching between them is instant. The host advertises while fewer than 3 are connected.
- BLE and ESP-NOW share the radio (software coexistence); expect a few ms extra latency, more with several BLE computers connected.
- A client releases all keys/buttons if the host is silent for 1.5 s.
- Media keys (Consumer Control) are forwarded. Keyboards are left in report protocol, because some disable their media-key interface in boot protocol; keyboards whose report protocol is not the 8-byte boot layout (N-key rollover) are not supported.
- Host and clients use their USB port, so their logs go to UART0 (GPIO43 TX). The host also sends its log over ESP-NOW to the log receiver, which prints it on its USB port (`/dev/ttyACM*`); the host keeps up to 4 KB until a receiver appears.

## Layout

```
firmware/host_usb        host firmware (ESP32-S3-LCD-1.47)
firmware/client_s3_usb   client dongle, ESP32-S3
firmware/log_receiver    host log over ESP-NOW (S3 SuperMini)
firmware/common          shared components (km_link, km_client, ble_hid)
tools/build_*.sh         build / flash each firmware (via tools/fw_build.sh)
tools/connect.sh         Linux: pair, trust and connect the BLE device (bluetoothctl)
tools/disconnect.sh      Linux: release the BLE device
```
