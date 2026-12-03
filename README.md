# BleKbdHost

[![Release](https://img.shields.io/github/v/release/tinyalg/BleKbdHost?label=release&style=plastic)](https://github.com/tinyalg/BleKbdHost/releases/latest)
[![Release Date](https://img.shields.io/github/release-date/tinyalg/BleKbdHost?style=plastic)](https://github.com/tinyalg/BleKbdHost/releases/latest)
[![Docs](https://img.shields.io/badge/docs-mkdocs-blue?style=plastic)](https://blekbdhost.tinyalg.com/)
[![License](https://img.shields.io/github/license/tinyalg/BleKbdHost?style=plastic)](https://github.com/tinyalg/BleKbdHost/blob/main/LICENSE)

**BleKbdHost** is a non-blocking **BLE HID Keyboard Host / Central (HOGP)** library for ESP32 and M5Stack built on **NimBLE-Arduino**.

It lets you connect external Bluetooth Low Energy keyboards to your ESP32, M5Stack, and M5StickC projects in a few lines of code. You provide your own UI for pairing, using simple hooks for your buttons, LEDs, or display.

## Key features

- **Pairing with BLE keyboards**<br>Connects to Bluetooth Low Energy keyboards that support the HID over GATT Profile (HOGP). Scans for new devices only during a timed window to prevent accidental pairing with nearby BLE devices.

- **Reconnection with paired keyboards**<br>Reconnects to saved keyboards using NimBLE security bonds, and caches device names in ESP32 NVS so your app can display them even while disconnected.

- **Non-blocking architecture**<br>Keeps your main `loop()` and UI rendering responsive by running BLE scanning, connection, encryption, and HID notification handling in a dedicated FreeRTOS background task.

- **State reporting for custom UIs**<br>Exposes connection state transitions (`pollStateChange()`), pairing countdown timers, active device names, and saved NVS device lists so you can drive displays or status LEDs directly from your main loop.

- **US and JIS (Japanese) keymaps**<br>Switches keymaps at runtime between US and JIS, including JIS-specific keys (`¥`, `ろ`, `半角/全角`, `無変換`, `変換`, `カタカナ/ひらがな`, `かな`, and `英数`) and 16-bit Consumer Control media keys.

- **Opt-in key release (key-up) events**<br>Supports optional key-up notifications (`setKeyReleaseEvents(true)` and `KeyEvent::pressed`) with N-key rollover tracking and automatic release on disconnect—ideal for games, emulators, and real-time controllers without breaking standard text input.

---

## Will my keyboard work?

Because Bluetooth keyboards vary widely in pairing security and HID report formats, check the criteria below before starting.

### Likely compatible (worth testing)

- **Bluetooth Low Energy (BLE / HOGP)** keyboards (typically Bluetooth 4.0 or later)
- Keyboards that pair **without requiring a 6-digit numeric PIN / Passkey** (`Just Works` pairing)
- **Keyboard-only** devices without a built-in touchpad or mouse
- Multi-OS keyboards switched to **Windows mode** (recommended over iOS / Mac mode, especially for JIS layouts)
- **Confirmed working models:**
  - THREEPPY MK108 (8-byte HID report, JIS layout)
  - BUFFALO BSKBB335SV (11-byte extended HID report, US layout)

### Known incompatible

- **Passkey-required keyboards:** Keyboards that require typing a 6-digit PIN during pairing (such as the Logicool / Logitech Pebble Keys 2 K380s) fail authentication with `Error::AuthFailed`.
- **Bluetooth Classic (BR/EDR) keyboards:** Older Bluetooth 2.0 / 3.0 keyboards don't use BLE HOGP (`0x1812`) and won't appear during scanning (`Error::PairingTimeout`).
- **Combo / touchpad keyboards:** Devices that prepend a 1-byte Report ID to GATT notifications (such as touchpad combo keyboards or 2.4 GHz + BLE combo keyboards) aren't decoded.
- **Bitmask media keys:** Consumer Control keys encoded as bitfields rather than 2-byte Usage IDs are ignored.

---

## Test your keyboard first

Before adding `BleKbdHost` to your own project, flash the **`QuickStart`** sketch to check whether your keyboard pairs, types, and reconnects properly:

👉 **[Get started & test your keyboard](https://blekbdhost.tinyalg.com/getting-started/)**

---

## Documentation

- **[Get started](https://blekbdhost.tinyalg.com/getting-started/)** 

    Flash `QuickStart`, test your keyboard compatibility, and add the library to your project.

- **[Examples](https://blekbdhost.tinyalg.com/examples/)** 

    Build instructions, screen layouts, touch and button controls, and serial commands for `QuickStart`, `ScreenWithoutTouch`, `M5Core2_Basic`, `M5Core2_KeyInspector`, and `KeyReleaseEvents`.

- **[API reference](https://blekbdhost.tinyalg.com/api/)** 

    Class methods, `KeyEvent` and `PairedDevice` structs, `SpecialKey` values, JIS character notes, and debug logging.

- **[Compatibility and HOGP notes](https://blekbdhost.tinyalg.com/compatibility/)** 

    Tested hardware and keyboards, HOGP protocol details, multi-OS keyboard mode tips, limitations, and raw report inspection.

- **[Design notes](https://blekbdhost.tinyalg.com/design/)**

    Architecture overview with NimBLE-Arduino, connection sequence, low-power scan strategy, and UI design decisions.
    
## License

Released under **The 3-Clause BSD License**.
