# 🔧 XIAO Debug Mate Firmware

This directory contains the main firmware source code for the XIAO Debug Mate. The firmware is structured as an **Arduino Library** and must be installed in your Arduino libraries folder to use.

## 📦 Installation

### Method 1: Copy to Arduino Libraries (Recommended)

Copy the entire `0_Firmware` folder to your Arduino libraries directory and rename it:

```bash
# macOS
cp -r 0_Firmware ~/Documents/Arduino/libraries/Seeed_Debugger

# Windows
xcopy /E /I 0_Firmware "%USERPROFILE%\Documents\Arduino\libraries\Seeed_Debugger"

# Linux
cp -r 0_Firmware ~/Arduino/libraries/Seeed_Debugger
```

### Method 2: Symbolic Link (For Development)

Create a symbolic link if you want to develop and modify the firmware:

```bash
# macOS / Linux
ln -s "$(pwd)/0_Firmware" ~/Documents/Arduino/libraries/Seeed_Debugger

# Windows (Run as Administrator)
mklink /D "%USERPROFILE%\Documents\Arduino\libraries\Seeed_Debugger" "%cd%\0_Firmware"
```

## 📁 Directory Structure

```
0_Firmware/
├── examples/
│   └── main/
│       └── main.ino      # Main Arduino sketch entry point
├── src/                  # Core library source files
│   ├── DapLink.*         # DAPLink debugger implementation
│   ├── StateMachine.*    # State machine framework
│   ├── StateManager.*    # State management
│   ├── MenuStates.*      # Main menu UI states
│   ├── FunctionUartState.*   # UART bridge function
│   ├── FunctionBaudState.*   # Baud rate configuration
│   ├── FunctionPowerState.*  # Power monitoring function
│   ├── InputTask.*       # Scroll wheel and button input handling
│   ├── DisplayContext.*  # Display management
│   ├── LvglStyle.*       # LVGL UI styling
│   ├── Tool.*            # Utility functions
│   ├── frame.*           # Boot animation frames
│   └── ...
├── library.properties    # Arduino library metadata
└── keywords.txt          # Syntax highlighting keywords
```

## 🚀 Getting Started

### Prerequisites

1. **Arduino IDE 2.x** or later
2. **ESP32 Board Package** installed via Board Manager. Built and run on **3.3.11**; the version
   this file named before was 3.1.3
3. All libraries from `1_Libraries/` installed (see [1_Libraries/README.md](../1_Libraries/README.md))
4. This firmware library installed (see Installation above)

### Step 1: Install Required Libraries

Copy all libraries from `1_Libraries/` to your Arduino libraries folder:

```bash
# macOS
cp -r ../1_Libraries/* ~/Documents/Arduino/libraries/

# Windows
xcopy /E /I ..\1_Libraries\* "%USERPROFILE%\Documents\Arduino\libraries\"

# Linux
cp -r ../1_Libraries/* ~/Arduino/libraries/
```

### Step 2: Modify ESP32 Core Files

> ℹ️ **Not needed on core 3.3.11.** Built with `USBMode=default`, `PartitionScheme=max_app_8MB` and
> `PSRAM=opi` and none of the three edits below, the firmware compiles, flashes, and enumerates as
> `CMSIS-DAP` on `0x0D28:0x0204` with a working SWD session. Verified on 2026-12-25 against a
> XIAO nRF52840, first over CMSIS-DAP v1 and then over v2. Right after flashing the device still
> presents the ESP32-S3's native USB-Serial/JTAG unit; one press of RESET switches it to TinyUSB.
>
> The three edits below are kept for the core versions that need them.

> ⚠️ **Important:** You must modify the ESP32 Arduino core files to disable default USB initialization, otherwise TinyUSB will conflict with the default USB stack.

**Locate the ESP32 core files:**

| OS | Path |
|----|------|
| 🍎 **macOS** | `~/Library/Arduino15/packages/esp32/hardware/esp32/3.1.3/cores/esp32/` |
| 🪟 **Windows** | `%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32\3.1.3\cores\esp32\` |
| 🐧 **Linux** | `~/.arduino15/packages/esp32/hardware/esp32/3.1.3/cores/esp32/` |

**Modify the following 3 files:**

#### File 1: `USB.cpp` (around line 352)
```cpp
// Before:
ESPUSB USB;

// After:
// ESPUSB USB;
```

#### File 2: `USB.h` (around line 119)
```cpp
// Before:
extern ESPUSB USB;

// After:
// extern ESPUSB USB;
```

#### File 3: `main.cpp` (around lines 98 and 101)
```cpp
// Before:
#if ARDUINO_USB_DFU_ON_BOOT && !ARDUINO_USB_MODE
    USB.enableDFU();
#endif
#if ARDUINO_USB_ON_BOOT && !ARDUINO_USB_MODE
    USB.begin();
#endif

// After:
#if ARDUINO_USB_DFU_ON_BOOT && !ARDUINO_USB_MODE
    // USB.enableDFU();
#endif
#if ARDUINO_USB_ON_BOOT && !ARDUINO_USB_MODE
    // USB.begin();
#endif
```

### Step 3: Configure Arduino IDE

Configure the following settings in Arduino IDE:

| Setting | Value |
|---------|-------|
| **Board** | XIAO ESP32S3 |
| **Partition Scheme** | Maximum APP (7.9MB APP No OTA/No FS) |
| **PSRAM** | OPI PSRAM |
| **USB Mode** | USB-OTG (TinyUSB) |

### Building without the Arduino IDE

`arduino-cli` builds it from this checkout without copying anything into the Arduino sketchbook and
without touching the installed core:

```bash
L=/tmp/xdm-libs
mkdir -p "$L" && cp -R 1_Libraries/* "$L"/ && rm -f "$L"/README.md
cp -R 0_Firmware "$L"/Seeed_Debugger
arduino-cli compile \
  --fqbn "esp32:esp32:XIAO_ESP32S3:USBMode=default,PartitionScheme=max_app_8MB,PSRAM=opi" \
  --libraries "$L" --build-path /tmp/xdm-build 0_Firmware/examples/main
cp /tmp/xdm-build/main.ino.bin 5_Release_firmware/firmware-v1.2.bin
```

`5_Release_firmware/flash.sh` then picks that file, because it takes the highest version it finds.

### Step 4: Open and Upload

1. In Arduino IDE, go to **File → Examples → Seeed All-in-one Debugger → main**
2. Or open `examples/main/main.ino` directly
3. Select the correct port (your XIAO Debug Mate)
4. Click **Upload**

> 💡 **Tip:** If the device is not detected, enter Boot Mode by holding BOOT button while pressing RESET.

## 🏗️ Architecture

The firmware uses a **State Machine** architecture for managing different operational modes:

```
┌─────────────────┐
│   Main Menu     │◄────────────────┐
└────────┬────────┘                 │
         │                          │
    ┌────┴────┐                     │
    ▼         ▼                     │
┌───────┐ ┌───────┐                 │
│ UART  │ │ Power │──── Back ───────┤
│ Mode  │ │ Mode  │                 │
└───┬───┘ └───────┘                 │
    │                               │
    ▼                               │
┌───────┐                           │
│ Baud  │──── Back ─────────────────┘
│ Rate  │
└───────┘
```

## 📦 Core Components

### State Machine (`StateMachine.*`)
- Manages application states and transitions
- Handles state initialization and cleanup
- Provides error state fallback

### Input Task (`InputTask.*`)
- Handles scroll wheel rotation
- Debounces button presses
- Detects long press events
- Sends events to state machine via FreeRTOS queue

### Display Context (`DisplayContext.*`)
- Manages LVGL display operations
- Controls 36-LED status matrix
- Interfaces with INA228 power monitor

### DAPLink (`DapLink.*`)
- Implements CMSIS-DAP protocol
- Provides SWD debugging interface
- Carries it over **CMSIS-DAP v2**: a vendor-class interface with two bulk endpoints, named
  `CMSIS-DAP v2 Interface`, which is the string probe-rs, OpenOCD and pyOCD look for

#### Why v2 and not HID

This was CMSIS-DAP v1 over USB HID until 2026-12-25. Both carry the same packets. HID is an
interrupt transfer the host polls for on a fixed interval, which this firmware set to 2 ms, so
every command cost at least that however small it was; bulk has no interval.

Measured on a XIAO nRF52840, sampling one 32-bit variable while the target runs, nine runs of five
seconds each:

| Transport | Samples per second | Per sample |
|---|---|---|
| v1, HID, 2 ms interval | 230 | 4.10 ms |
| v2, bulk | 1213 to 1242 in eight of nine runs | 0.77 ms |

The packet size is 64 bytes either way, since this part is full speed. What fell away is the
polling interval. One run in nine managed only 100 samples with no slower samples in it, and what
held it up is not established.

**Windows needs one thing this firmware cannot give it.** A Windows host binds the WinUSB driver by
reading a Microsoft OS 2.0 descriptor offered through the BOS descriptor, and Arm specifies the
interface GUID `{CDB3B5AD-293B-4663-AA36-1AAE46463776}` for CMSIS-DAP v2. The ESP32 Arduino core
defines `tud_descriptor_bos_cb` and `tud_vendor_control_xfer_cb` itself in
`cores/esp32/esp32-hal-tinyusb.c`, and its Microsoft descriptor is a `static const` array carrying
WebUSB's GUID with no hook to replace it; a definition written in this firmware is dropped by the
linker. macOS and Linux are unaffected, because every host matches the interface string instead. A
Windows user can bind WinUSB by hand with Zadig.

**Only v2 is built.** DAPLink ships firmware carrying both transports, and that is worth adding the
day a host turns up that cannot do v2. It is not free here: the ESP32-S3 has five IN endpoints
including endpoint 0, and endpoint 0 with the CDC pair and one bulk IN already uses four.

## 🔧 Key Functions

### Main Menu Functions

| Function | Description |
|----------|-------------|
| **UART Mode** | Serial monitor & UART passthrough |
| **Power Mode** | Precision power profiling (μA level) |

### UART Mode Features
- Configurable baud rate (9600 - 921600)
- Real-time TX/RX data visualization on display
- 36-LED matrix shows current baud rate

### Power Mode Features
- Real-time voltage/current display
- μA level precision (factory-calibrated)
- Peak/valley identification

## ⚙️ Configuration

### Hardware Pins (defined in `Global.h`)

```cpp
#define BOOT_BTN 0
#define ENCODER_PINA 18
#define ENCODER_PINB 17
#define UART_SWITCH 48
#define LED_DATA 9
#define LED_CLOCK 7
#define LED_LATCH 8
```

### Display Settings

```cpp
#define TFT_HOR_RES   240
#define TFT_VER_RES   296
#define TFT_ROTATION  LV_DISPLAY_ROTATION_90
```

## 🐛 Debugging

Serial debug output is available at the configured baud rate:

```cpp
ShowSerial.begin(FunctionBaudState::m_baudRate);
```

Debug messages can be viewed via the Arduino Serial Monitor.

## 📝 Adding New States

To add a new function state:

1. Create new state files (e.g., `NewFunctionState.h/.cpp`) in the `src/` folder
2. Inherit from `State` base class
3. Implement required virtual methods:
   - `enter()` - Called when entering state
   - `exit()` - Called when leaving state
   - `handleEvent()` - Process user input events
4. Register state in `main.ino`:
   ```cpp
   NewFunctionState* newState = new NewFunctionState();
   stateManager->registerState(newState);
   ```
5. Add menu item in MainMenuState

## ⚠️ Troubleshooting

### Library Not Found

If Arduino IDE can't find the library:
1. Make sure the folder is named correctly in the libraries directory
2. Restart Arduino IDE after installing
3. Check **File → Examples** to see if "Seeed All-in-one Debugger" appears

### Compilation Errors

1. Ensure all dependencies from `1_Libraries/` are installed
2. Check that ESP32 board package version is 3.1.3
3. Verify Arduino IDE settings match the table above
4. **If you see USB-related errors:** Make sure you've modified the ESP32 core files (see Step 2)

### USB Conflict / TinyUSB Not Working

If DAPLink or USB functionality doesn't work:
1. Verify you've commented out the USB initialization in the ESP32 core files
2. Make sure you modified all 3 files: `USB.cpp`, `USB.h`, and `main.cpp`
3. Restart Arduino IDE after modifying core files

### Upload Failed

1. Enter Boot Mode: Hold BOOT → Press RESET → Release BOOT
2. Select the correct COM port
3. Try a different USB cable (use data cable, not charge-only)

## 📄 License

Part of the XIAO Debug Mate open-source hardware project by Seeed Studio.
