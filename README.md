<div align="center">

**A custom firmware for the M5Stack Cardputer-Adv (ESP32-S3), built around a Lua interpreter.**

[![MCU](https://img.shields.io/badge/MCU-ESP32--S3-000000?style=for-the-badge&logo=espressif&logoColor=white)](#hardware)
[![Lua](https://img.shields.io/badge/Apps-Lua-000000?style=for-the-badge&logo=lua&logoColor=white)](#lua-api)
[![PlatformIO](https://img.shields.io/badge/Built_with-PlatformIO-000000?style=for-the-badge&logo=platformio&logoColor=white)](#building)
[![License](https://img.shields.io/badge/License-GNU_GPL-000000?style=for-the-badge)](LICENSE.md)

### [Open Singularity Flasher](https://kacpx-pl.github.io/Singularity-Firmware/)

[Hardware](#hardware) |
[Flashing](#flashing) |
[Building](#building) |
[Lua API](#lua-api) |
[SD Card](#sd-card-structure) |
[License](#license)

</div>

> [!IMPORTANT]
> A microSD card is **required** to use this firmware.

---

## Hardware

### Required

- **M5Stack Cardputer-Adv** (ESP32-S3)
- **microSD card** (32 GB recommended, FAT32)

### Optional modules

> **📡 Grove IR receiver**<br>
> For IR capture.

> **📻 CC1101 Cap**<br>
> Sub-GHz radio and NFC add-on.

## Flashing

Use the **[Singularity Flasher](https://kacpx-pl.github.io/Singularity-Firmware/)** in your browser.

> [!WARNING]
> **Remove the SD card** before flashing.

1. Hold the <kbd>G0</kbd> button and connect the USB-C cable.
2. Press **Connect** and select the port.
3. Select the firmware version.
4. Press **Flash** and wait until flashing finishes.
5. Done! Disconnect the cable and boot the device normally.

> [!NOTE]
> The flasher is in **beta**, so there may be bugs.
> If you don't want to use it, download the files from [Releases](https://github.com/Kacpx-PL/Singularity-Firmware/releases).

## Building

Built with [PlatformIO](https://platformio.org/). Framework: **Arduino**.

## Lua API

See the documentation README inside the [`LuaApps`](LuaApps/) folder.

## SD Card Structure

An example structure can be seen in the [`sd_files`](sd_files/) README.

## License

Released under the [GNU General Public License](LICENSE.md).