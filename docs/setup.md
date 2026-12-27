# Setting up a computer for Aria

What to install to work on Aria on a new machine. There are three independent parts; install only what you need:

| To | You need |
| --- | --- |
| [Build and flash the firmware](#1-firmware) | ESP-IDF v6.1 |
| [Send audio from the command line](#2-audio-tools) | ffmpeg, nc, Python 3 |
| [Change the circuit board](#3-circuit-board) | KiCad 9, Freerouting, librsvg |

Tried on 2026-12-23 in empty Ubuntu 24.04 (x64) containers: installing everything, building the firmware, the PC tests, and drawing,
checking and exporting the board. The macOS steps follow the makers' instructions but
**have not been tried with this project**. On Windows, use Ubuntu 24.04 in WSL 2.

First, for all three:

```bash
git clone https://github.com/madhukartemba/aria.git
cd aria
```

## 1. Firmware

Needs about 6 GB of disk space and Python 3.10 or newer.

**Ubuntu**

```bash
sudo apt install git wget flex bison gperf python3 python3-pip python3-venv cmake ninja-build ccache \
    libffi-dev libssl-dev dfu-util libusb-1.0-0
sudo usermod -aG dialout $USER       # access to the USB port; log out and in again afterwards
```

**macOS** (with [Homebrew](https://brew.sh))

```bash
xcode-select --install
brew install cmake ninja dfu-util ccache python3
```

**Both:** ESP-IDF itself, exactly v6.1:

```bash
mkdir -p ~/esp && cd ~/esp
git clone -b v6.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3,esp32     # esp32: only for the Bluetooth radio of hardware/s3-modules
```

Build and flash, from the `aria` folder:

```bash
. ~/esp/esp-idf/export.sh            # once in every new terminal
cd firmware
idf.py build                         # the first build also downloads three components
idf.py -p /dev/ttyUSB0 flash monitor # the board's port marked "UART"; Ctrl+] ends the monitor
```

- On a Mac the port is called `/dev/cu.usbserial-…` or `/dev/cu.wchusbserial…`: `ls /dev/cu.*` lists them.
- The chip type (`esp32s3`) and all options come from `sdkconfig.defaults`; there is no need for `idf.py set-target`.
- **Not in the repository:** `firmware/sdkconfig.secrets` with your Wi-Fi name and password. It is optional: without it, set up Wi-Fi from
  a phone. To take it along, copy the file by hand and never commit it. The format is in the [README](../README.md#build-and-flash).

## 2. Audio tools

| | Install |
| --- | --- |
| Ubuntu | `sudo apt install ffmpeg netcat-openbsd python3` |
| macOS | `brew install ffmpeg python3` |

- `tools/sync.py` needs only Python and ffmpeg, no packages from pip.
- `tools/send.sh` is for Linux: it uses `getent` and the `-N` option of OpenBSD's nc, which macOS does not have. On a Mac, use AirPlay or `sync.py`.
- For names like `aria.local`, Linux needs `sudo apt install avahi-daemon libnss-mdns`. The speaker's IP address always works.

The PC tests of the equalizer and the synchronization need a C compiler (`sudo apt install build-essential`; on a Mac it comes with
`xcode-select`). From `firmware/test`:

```bash
gcc -O2 -Wall -I../main eq_test.c ../main/eq_dsp.c -lm -o /tmp/eq_test && /tmp/eq_test
gcc -O2 -Wall -I../main sync_test.c ../main/sync_core.c -lm -o /tmp/sync_test && /tmp/sync_test
```

## 3. Circuit board

To **look at** the board, KiCad alone is enough: open `hardware/s3/aria-s3.kicad_pro`. The scripts need more, and
**KiCad 9** (made with 9.0.9). Do not run them with KiCad 10: it saves a file format that KiCad 9 cannot open.

**Ubuntu**

```bash
sudo add-apt-repository ppa:kicad/kicad-9.0-releases
sudo apt update
sudo apt install kicad kicad-footprints kicad-symbols librsvg2-bin zip
sudo apt install kicad-packages3d    # optional, 3 GB or more: 3D models of the parts, for the pictures and the STEP file
```

**macOS:** install KiCad 9 from [kicad.org](https://www.kicad.org/download/macos/), then

```bash
brew install librsvg
export PATH="/Applications/KiCad/KiCad.app/Contents/MacOS:$PATH"      # for kicad-cli
export PYTHON=/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
```

The scripts need KiCad's own Python module `pcbnew`. On Ubuntu the system's `python3` has it (not one from pyenv, conda or a
virtual environment, nor the one that `export.sh` of ESP-IDF turns on: use another terminal). On a Mac it is only in KiCad's Python.

**Freerouting 2.6.0**, the autorouter: download `freerouting-cli-2.6.0-…` for your system from its
[release page](https://github.com/freerouting/freerouting/releases/tag/v2.6.0). It does not need Java.

| Computer | File |
| --- | --- |
| Linux, Intel or AMD | `freerouting-cli-2.6.0-linux-x64.tar.gz` |
| Linux, ARM | `freerouting-cli-2.6.0-linux-arm64.tar.gz` |
| Mac with Apple chip | `freerouting-cli-2.6.0-macos-arm64.tar.gz` |
| Mac with Intel chip | `freerouting-cli-2.6.0-macos-x64.tar.gz` |

```bash
mkdir -p ~/.local/bin && tar xzf freerouting-cli-2.6.0-*.tar.gz -C ~/.local/bin
export PATH="$HOME/.local/bin:$PATH"
```

If a Mac refuses to start it because it was downloaded: `xattr -d com.apple.quarantine ~/.local/bin/freerouting-cli`.

Then:

```bash
cd hardware/s3
./build.sh            # draw, route (up to half an hour), check, export
```

- `./build.sh keep` skips the routing and uses the last one again. It is in `out/`, which is not in the repository: on a new machine the
  first run has to route, and the result will not be the same as the board in the repository. To keep that one, do not run the scripts.
- If KiCad's libraries are somewhere else, set `KICAD9_FOOTPRINT_DIR` and `KICAD9_SYMBOL_DIR`.
- What the scripts do is in [hardware/s3/README.md](../hardware/s3/README.md).

## Is everything there?

| Command | Should say |
| --- | --- |
| `idf.py --version` (after `export.sh`) | `ESP-IDF v6.1` |
| `ffmpeg -version` | any version; made with 6.1 |
| `kicad-cli version` | `9.0.…` |
| `${PYTHON:-python3} -c "import pcbnew; print(pcbnew.Version())"` | `9.0.…` |
| `rsvg-convert --version` | any version; made with 2.58 |
| `which freerouting-cli` | a path |
