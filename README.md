# Steam-Controller-ps3-ps4-adapter
Make ps3 and ps4 understand and work with Steam Controller 2015

Firmware for using a 2015 Steam Controller as a PS3 or PS4 controller through an ESP32-S3.

Based on [OGX-Wireless-Lite](https://github.com/badummtss/OGX-Wireless-Lite), commit `90ed1fa`. See `LICENSE` and the licenses under `components/` for licensing details.

**The BTstack patches in `components/patches` are already applied. Do not apply them again.**

## Features

- Steam Controller input, including trackpad aiming and glide
- Back-button lock and controller vibration
- PS3 and PS4 USB modes by pressing BOOT button 
- Mode switching
- Status LED indicators
- PS3 USB retry behavior
- Support of Vibration but only on PS4
## Requirements

- ESP32-S3 board
- Linux
- ESP-IDF `v5.1.3`
- Python supported by the ESP-IDF environment
- USB cable capable of data transfer

The project uses the ESP-IDF Python environment. Avoid putting a separate Python installation, such as uv’s Python, first in `PATH` after sourcing `export.sh`.

## if you don't want to build it by your self.
- Check releases for .bin file and flash it on https://adafruit.github.io/Adafruit_WebSerial_ESPTool/
- At website select your ESP and upload file at Offset: 0x0 (first one) after upload press program button. 
## To flash ESP32 S3 Zero:
 - Hold Boot button.
  - Plug cable while holding Boot button press Reset button.
Please check does your cable can transfer data because some of cheap cable meant for charging only.
  
  


## Install ESP-IDF

If ESP-IDF `v5.1.3` is not installed:

```bash
mkdir -p ~/esp
cd ~/esp
git clone -b v5.1.3 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
```

## Get the project

Clone the repository recursively. Keep the directory name `ogxl` if you want the generated application image to be named `ogxl.bin`:

```bash
cd ~/esp
git clone --recursive https://github.com/Marhau-devoloper/Steam-Controller-ps3-ps4-adapter.git ogxl
cd ~/esp/ogxl
```

If you already cloned the project into another directory, use that directory instead of `~/esp/ogxl` in the commands below. The application `.bin` filename will match the project directory name.

## Build

Run these commands from the project root:

```bash
export IDF_PATH="$HOME/esp/esp-idf"
. "$IDF_PATH/export.sh"

# Use ESP-IDF's Python environment for project tools.
export PATH="$HOME/.espressif/python_env/idf5.1_py3.12_env/bin:$PATH"

python -m pip install "idf-component-manager>=1.5,<2"

cd components/btstack/port/esp32
python integrate_btstack.py
cd ../../../..

idf.py fullclean
idf.py build
```

The integration script copies BTstack into `$IDF_PATH/components`. Run it before building. Do not apply the patches in `components/patches` again.

A successful build produces the bootloader, partition table, and application image in `build/`. For example, with a project directory named `ogxl`, the application image is `build/ogxl.bin`.

## Flash directly from the command line

The simplest way to flash is with `idf.py`. Replace `/dev/ttyACM0` with your ESP32-S3 serial port:

```bash
idf.py -p /dev/ttyACM0 flash
```

To monitor serial output after flashing:

```bash
idf.py -p /dev/ttyACM0 monitor
```

Press `Ctrl+]` to exit the monitor.

If the board does not connect, check the correct port and put the board into download mode if necessary. Linux serial ports are commonly named `/dev/ttyACM0` or `/dev/ttyUSB0`.

## Make one merged `.bin` file

From the project root, merge the three build images into one file. This command uses the underscore-style command and options supported by older esptool releases:

```bash
python -m esptool --chip esp32s3 merge_bin \
  --output steam-ps3-ps4.bin \
  --flash_mode dio --flash_size 4MB --flash_freq 80m \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0x10000 build/ogxl.bin
```

If your project directory has a different name, replace `build/ogxl.bin` with the application `.bin` generated in your `build/` directory.

The merged image can be flashed from the command line at offset `0x0`:

```bash
python -m esptool --chip esp32s3 --port /dev/ttyACM0 --baud 460800 \
  --before default_reset --after hard_reset \
  write_flash --flash_mode dio --flash_size 4MB --flash_freq 80m \
  0x0 steam-ps3-ps4.bin
```

Replace `/dev/ttyACM0` with the board’s serial port.

## Flash with Adafruit WebSerial ESPTool

Select `steam-ps3-ps4.bin` and flash it at offset **`0x0`**.

The merged image already contains the bootloader, partition table, and application image. Do not flash the merged image at `0x10000`.

## Source layout

| Path | Purpose |
|---|---|
| `components/bluepad32/parser/uni_hid_parser_steam.c` | Steam Controller input, back-button lock, and vibration |
| `components/bluepad32/bt/uni_bt_le.c` | Bluetooth controller discovery |
| `src/right_pad.h` | Trackpad aiming and glide tuning values |
| `src/status_led.c` | LED colors and blinking |
| `src/usbd_task.cpp` | USB loop, BOOT button, and PS3 USB retry |
| `src/usbd/drivers/ps4/` | PS4 USB mode |
| `src/usbd/drivers/dinput/` | PS3 USB mode |
| `src/user_settings/input_mode.cpp` | PS3/PS4 mode switching |

## Troubleshooting

### `idf.py: command not found`

Source ESP-IDF in the current terminal:

```bash
. ~/esp/esp-idf/export.sh
```

### `Cannot import module "click"`

ESP-IDF’s Python environment may not be first in `PATH`. Run:

```bash
export PATH="$HOME/.espressif/python_env/idf5.1_py3.12_env/bin:$PATH"
python -c 'import click; print(click.__file__)'
```

Then retry the build.

### BTstack component cannot be resolved

Confirm that the integration step has been run from the BTstack ESP32 port directory:

```bash
cd ~/esp/ogxl/components/btstack/port/esp32
python integrate_btstack.py
cd ~/esp/ogxl
idf.py build
```

### Serial port permission or connection errors

Confirm the selected serial port and that no other program is using it. If the board does not enter download mode automatically, use its BOOT and RESET buttons according to the board’s instructions.
