# BleKbdHost

**BleKbdHost** is a non-blocking **BLE HID Keyboard Host (HOGP)** library for ESP32 and M5Stack built on **NimBLE-Arduino 2.5.2**.

**BleKbdHost** turns your ESP32 into a **central host (receiver)** so you can connect off-the-shelf Bluetooth Low Energy keyboards directly to your embedded projects.

## Key features

- **Pairing with BLE keyboards**

    Connects to Bluetooth Low Energy keyboards that support the HID over GATT Profile (HOGP). Scans for new devices only during a timed window to prevent accidental pairing with nearby BLE devices.

- **Reconnection with paired keyboards**

    Reconnects to saved keyboards using NimBLE security bonds, and caches device names in ESP32 NVS so your app can display them even while disconnected.

- **Non-blocking architecture**

    Keeps your main `loop()` and UI rendering responsive by running BLE scanning, connection, encryption, and HID notification handling in a dedicated FreeRTOS background task.

- **State reporting for custom UIs**

    Exposes connection state transitions (`pollStateChange()`), pairing countdown timers, active device names, and saved NVS device lists so you can drive displays or status LEDs directly from your main loop.

- **US and JIS (Japanese) keymaps**

    Switches keymaps at runtime between US and JIS, including JIS-specific keys (`¥`, `ろ`, `半角/全角`, `無変換`, `変換`, `カタカナ/ひらがな`, `かな`, and `英数`) and 16-bit Consumer Control media keys.

---

## Try `QuickStart` right away

Clone this repository and flash the `quickstart` environment defined in `platformio.ini` to test your BLE keyboard without creating a new project or copying files:

```bash
git clone https://github.com/tinyalg/BleKbdHost.git
cd BleKbdHost
pio run -e quickstart -t upload -t monitor
```

1. On first boot (when no bond is saved), the ESP32 starts a **30-second pairing scan**. Put your BLE keyboard into pairing mode.
2. Once `[State] Connected to: <Keyboard Name>` appears in the Serial Monitor (`115200` bps), type on your keyboard to see decoded characters.
3. On subsequent boots, press any key on your keyboard to wake it up and reconnect. Send **`p`** in the Serial Monitor to pair another keyboard, or send **`u`** to clear all saved bonds.

> **Board selection:** The `quickstart` environment targets generic `esp32dev` boards. On **M5Stack Core2**, run `pio run -e m5core2_quickstart -t upload -t monitor` instead so `M5Unified` initializes power management and mutes speaker noise, or try the touchscreen apps (`m5core2_basic` and `m5core2_inspector`).

---

## Add to your PlatformIO project

1. Add `NimBLE-Arduino` (**v2.5.2 or later**) and `BleKbdHost` to `lib_deps` in your `platformio.ini`:

```ini
lib_deps =
    h2zero/NimBLE-Arduino@^2.5.2
    https://github.com/tinyalg/BleKbdHost.git
```

2. Initialize `BleKbdHost` and poll state changes and key events in `loop()`:

```cpp
#include <Arduino.h>
#include "BleKbdHost.h"

BleKbdHost keyboard;

void setup() {
    Serial.begin(115200);
    // keyboard.setLayout(BleKbdHost::Layout::JIS); // Optional: JIS layout
    keyboard.begin("ESP32-BleHost");

    if (!keyboard.hasSavedBond()) {
        keyboard.startPairing(30000); // Open a 30-second pairing window
    }
}

void loop() {
    BleKbdHost::State state;
    if (keyboard.pollStateChange(state)) {
        if (state == BleKbdHost::State::Connected) {
            Serial.printf("Connected to: %s\n", keyboard.getDeviceName());
        }
    }

    BleKbdHost::KeyEvent ev;
    while (keyboard.pollEvent(ev)) {
        if (ev.ascii != 0) {
            Serial.print(ev.ascii);
        }
    }
    delay(10);
}
```

For the full serial sketch with startup bond listing and `p` and `u` commands, see [`examples/QuickStart/QuickStart.ino`](examples/QuickStart/QuickStart.ino).


## Add to your Arduino IDE project

1. Install **esp32** (v3.3.12 or later) by Espressif Systems in **Tools → Board → Boards Manager**.
2. Install libraries in **Tools → Manage Libraries**.
    - **NimBLE-Arduino** (**v2.5.2 or later**)
    - **M5Unified** (v0.2.29 or later), if you have an M5Stack board
3. Download this repository as a ZIP file from GitHub and select **Sketch → Include Library → Add .ZIP Library...** (once registered in Library Manager, you can install **BleKbdHost** directly from **Manage Libraries**).
4. Open **File → Examples → BleKbdHost → QuickStart** and upload to your board.

---

## Compatibility summary

- **Requirements:** ESP32 Arduino framework and `h2zero/NimBLE-Arduino` **v2.5.2 or later**.
- **Tested hardware:** HiLetgo ESP32 NodeMCU development board (`ESP32-WROOM-32D` / `esp32dev`) and Core2 For AWS (M5Stack Core2 main control unit and M5GO-Bottom For AWS expansion base).
- **Tested keyboards:** THREEPPY MK108 (8-byte HID input report, JIS layout) and BUFFALO BSKBB335SV (11-byte extended HID input report, US layout).
- **Known limitations:** Supports **Just Works** pairing only. Keyboards requiring 6-digit Passkey Entry (such as the Logitech / Logicool Pebble Keys 2 K380s) and composite devices that prepend a 1-byte Report ID (such as touchpad combo keyboards) aren't supported.

---

## Documentation

- **[Get started](https://github.com/tinyalg/BleKbdHost/blob/v0.1.1/docs/getting-started.md)** 

    Requirements, PlatformIO installation, full `QuickStart` sketch, and connection state lifecycle.

- **[Examples](https://github.com/tinyalg/BleKbdHost/blob/v0.1.1/docs/examples.md)** 

    Build instructions, screen layouts, touch and button controls, and serial commands for `QuickStart`, `M5Core2_Basic`, and `M5Core2_KeyInspector`.

- **[API reference](https://github.com/tinyalg/BleKbdHost/blob/v0.1.1/docs/api.md)** 

    Class methods, `KeyEvent` and `PairedDevice` structs, `SpecialKey` values, JIS character notes, and debug logging.

- **[Compatibility and HOGP notes](https://github.com/tinyalg/BleKbdHost/blob/v0.1.1/docs/compatibility.md)** 

    Tested hardware and keyboards, HOGP protocol details, multi-OS keyboard mode tips, limitations, and raw report inspection.

## License

Released under **The 3-Clause BSD License**.
