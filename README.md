# BleKbdHost

[![Release](https://img.shields.io/github/v/release/tinyalg/BleKbdHost?label=release&style=plastic)](https://github.com/tinyalg/BleKbdHost/releases/latest)
[![Release Date](https://img.shields.io/github/release-date/tinyalg/BleKbdHost?style=plastic)](https://github.com/tinyalg/BleKbdHost/releases/latest)
[![Docs](https://img.shields.io/badge/docs-mkdocs-blue?style=plastic)](https://blekbdhost.tinyalg.com/)
[![License](https://img.shields.io/github/license/tinyalg/BleKbdHost?style=plastic)](https://github.com/tinyalg/BleKbdHost/blob/main/LICENSE)

**BleKbdHost** is a non-blocking **BLE HID Keyboard Host / Central (HOGP)** library for ESP32 (Arduino & native ESP-IDF), built on **NimBLE-Arduino** / **esp-nimble-cpp**.

Connect commercial Bluetooth Low Energy keyboards to ESP32 and M5Stack projects in a few lines of code. You provide your own UI for pairing, using simple hooks for your buttons, LEDs, Serial, or display.

BLE scanning, SMP encryption, 6-digit PIN pairing, Report Map parsing, and fast reconnection run in a background FreeRTOS task—leaving your UI loop completely non-blocking.

## Quick look

Identical C++ API across <strong>Arduino</strong> (`setup()` / `loop()`) and <strong>ESP-IDF</strong> (`app_main()`):

```cpp
#include "BleKbdHost.h"

BleKbdHost keyboard;

// --- 1. Initialize once at startup ---
keyboard.setPasscodePairing(true); // Support 6-digit PIN keyboards (auto-fallback to Just Works)
// keyboard.setLayout(BleKbdHost::Layout::JIS); // Optional: US (default) or JIS layout
keyboard.begin("ESP32-BleHost");

if (!keyboard.hasSavedBond()) {
    keyboard.startPairing(30000);  // Non-blocking 30s scan for new BLE HID keyboards
}

// --- 2. Poll inside your main loop or FreeRTOS task (never blocks UI) ---
// Trigger from your own button, touchscreen, or console:
//   keyboard.startPairing(30000); / keyboard.cancelPairing(); / keyboard.requestUnpair();

BleKbdHost::State state;
if (keyboard.pollStateChange(state)) {
    if (state == BleKbdHost::State::Connected) {
        printf("Connected to: %s\n", keyboard.getDeviceName());
    }
}

// Prompt 6-digit passcode only when requested by the keyboard (e.g., Logicool / Logitech)
uint32_t passcode = 0;
if (keyboard.pollPasscode(passcode)) {
    printf("Type %06lu on your keyboard and press Enter\n", (unsigned long)passcode);
}

// Read decoded ASCII, special/navigation keys, modifiers, and media keys
BleKbdHost::KeyEvent ev;
while (keyboard.pollEvent(ev)) {
    if (ev.ascii != 0) {
        putchar(ev.ascii);
    }
}
```

Call `BleKbdHost` methods from a single loop or task (such as Arduino `loop()`) to keep all keyboard input and state handling in one place.

---

## Key features

- <strong>Keyboard pairing (`Just Works` & 6-digit Passcode)</strong><br>Implements BLE HOGP Central security with both `Just Works` and opt-in 6-digit `Passkey Entry` (MITM) pairing (`setPasscodePairing(true)`), automatically falling back when pairing with `NoInputNoOutput` keyboards.

- **Automatic reconnection & NVS persistence**<br>Remembers paired keyboards and their names across reboots, reconnecting quickly from keyboard sleep while keeping standby power low.

- **UI-agnostic, non-blocking hooks**<br>Never locks you into a display library or button pin. Drive status LEDs, touchscreens, or serial prompts via `pollStateChange()`, `pollPasscode()`, `getPairingRemainingSec()`, and `getPairedDevice()`.

- **US/JIS keymaps, numeric keypad, and media keys**<br>Switches at runtime between US and JIS (`¥`, `ろ`, `半角/全角`, `無変換`, `変換`, `カタカナ/ひらがな`, `かな`, `英数`), handles numeric keypads with host-side `NumLock`, and parses HID Report Maps (`0x2A4B`) to decode both 16-bit array and 1-bit bitmap Consumer Control media keys.

- **Opt-in key release (key-up) events**<br>Enable `setKeyReleaseEvents(true)` to track held keys (`ev.pressed`) with N-key rollover and synthetic release on disconnect—ideal for games, emulators, and controllers without breaking standard `ev.ascii` text loops.

---

## Installation

### PlatformIO (Arduino)

Add to `platformio.ini`:

```ini
lib_deps =
    h2zero/NimBLE-Arduino@^2.5.2
    tinyalg/BleKbdHost
```

### Arduino IDE

Install **BleKbdHost** (and its dependency **NimBLE-Arduino** v2.5.2+) from **Tools → Manage Libraries**, then open **File → Examples → BleKbdHost → QuickStart**.

### ESP-IDF (ESP Component Registry)

Requires **ESP-IDF v5.0+**. Add the component (`h2zero/esp-nimble-cpp` is resolved automatically):

```bash
idf.py add-dependency "tinyalg/blekbdhost"
```

Or create a ready-to-build project from the included `idf_quickstart` example:

```bash
idf.py create-project-from-example "tinyalg/blekbdhost:idf_quickstart"
```

> Enable NimBLE Central/Observer roles and `CONFIG_BT_NIMBLE_NVS_PERSIST=y` in `sdkconfig.defaults`. See the [ESP-IDF setup guide](https://blekbdhost.tinyalg.com/getting-started/#using-with-esp-idf) for details.

---

## Test your keyboard first

Supports standard BLE HOGP keyboards (`Just Works` and 6-digit PIN models, keyboard-only devices without built-in touchpads; Bluetooth Classic 2.0/3.0 keyboards are not supported). Flash `QuickStart` first to verify your keyboard in 60 seconds:

👉 **[Get started & check keyboard compatibility](https://blekbdhost.tinyalg.com/getting-started/)**

---

## Documentation

- **[Get started](https://blekbdhost.tinyalg.com/getting-started/)** 

    Flash `QuickStart` (Arduino & ESP-IDF), verify keyboard compatibility, and wire UI hooks.

- **[Examples](https://blekbdhost.tinyalg.com/examples/)** 

    `QuickStart`, `ScreenWithoutTouch`, `M5Core2_Basic`, `M5Core2_KeyInspector`, `KeyReleaseEvents`, `M5_TypingBench`, and ESP-IDF `idf_quickstart`.

- **[API reference](https://blekbdhost.tinyalg.com/api/)** 

    Class methods, `KeyEvent` and `PairedDevice` structs, `SpecialKey` values, JIS notes, and debug logging.

- **[Compatibility and HOGP notes](https://blekbdhost.tinyalg.com/compatibility/)** 

    Tested boards and keyboards, HOGP protocol details, multi-OS / Fn-lock tips, and limitations.

- **[Design notes](https://blekbdhost.tinyalg.com/design/)**

    Background FreeRTOS architecture, connection sequence, scan duty-cycle policy, and slave-latency deferral.
    
## License

Released under **The 3-Clause BSD License**.
