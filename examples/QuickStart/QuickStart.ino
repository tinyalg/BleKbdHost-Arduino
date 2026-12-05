// Uncomment the next line on M5Stack Core2 in Arduino IDE to initialize power management:
// #define USE_M5UNIFIED
#ifdef USE_M5UNIFIED
#include <M5Unified.h>
#endif
#include <Arduino.h>
#include "BleKbdHost.h"

BleKbdHost keyboard;

const char* errorToString(BleKbdHost::Error err) {
    switch (err) {
        case BleKbdHost::Error::PairingTimeout:  return "PairingTimeout";
        case BleKbdHost::Error::ConnectFailed:   return "ConnectFailed";
        case BleKbdHost::Error::AuthFailed:      return "AuthFailed";
        case BleKbdHost::Error::NoHidService:    return "NoHidService";
        case BleKbdHost::Error::SubscribeFailed: return "SubscribeFailed";
        default:                                 return nullptr;
    }
}

void printPairedDevices() {
    int count = keyboard.getPairedCount();
    Serial.printf("Saved keyboards (%d):\n", count);
    if (count == 0) {
        Serial.println("  (none)");
        return;
    }
    for (int i = 0; i < count; i++) {
        BleKbdHost::PairedDevice dev;
        if (keyboard.getPairedDevice(i, dev)) {
            const char* name = (dev.name[0] != '\0') ? dev.name : "(unknown)";
            Serial.printf("  %s %d: %s [%s]\n",
                          dev.connected ? "*" : "-",
                          i + 1,
                          name,
                          dev.address);
        }
    }
}

void printState(BleKbdHost::State state) {
    switch (state) {
        case BleKbdHost::State::Idle:
            Serial.println("[State] Idle (Send 'p' to pair)");
            break;
        case BleKbdHost::State::WaitingReconnect:
            Serial.println("[State] WaitingReconnect (Send 'p' to pair new, 'u' to unpair)");
            break;
        case BleKbdHost::State::PairingScan:
            Serial.printf("[State] PairingScan (%lus)... (Send 'p' to cancel)\n",
                          (unsigned long)keyboard.getPairingRemainingSec());
            break;
        case BleKbdHost::State::Connecting:
            Serial.println("[State] Connecting...");
            break;
        case BleKbdHost::State::Connected:
            Serial.printf("[State] Connected to: %s\n", keyboard.getDeviceName());
            break;
    }

    const char* errStr = errorToString(keyboard.getLastError());
    if (errStr != nullptr) {
        Serial.printf("  [LastError] %s\n", errStr);
    }
}

void setup() {
#ifdef USE_M5UNIFIED
    // Initialize power management (mutes speaker noise on Core2) and show banner
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setTextSize(2);
    M5.Display.println("BleKbdHost");
    M5.Display.println("QuickStart\n");
    M5.Display.println("Open Serial Monitor");
    M5.Display.println("(115200 bps)");
#endif

    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== BleKbdHost QuickStart ===");

    // Optional: Use Japanese (JIS) layout instead of default US layout
    // keyboard.setLayout(BleKbdHost::Layout::JIS);

    // Enable 6-digit passcode prompt on Serial Monitor (required by Logitech, etc.)
    // Remove or set to false on headless boards without Serial/display output.
    keyboard.setPasscodePairing(true);

    keyboard.begin("ESP32-BleHost");
    printPairedDevices();

    // If no keyboard has been paired yet, open a 30-second pairing window
    if (!keyboard.hasSavedBond()) {
        Serial.println("Starting 30-second pairing scan...");
        keyboard.startPairing(30000);
    }
}

void loop() {
    // Serial commands: 'p' to start/cancel pairing, 'u' to unpair saved bonds
    while (Serial.available() > 0) {
        char cmd = (char)Serial.read();
        if (cmd == 'p' || cmd == 'P') {
            BleKbdHost::State cur = keyboard.getState();
            if (cur == BleKbdHost::State::PairingScan || cur == BleKbdHost::State::Connecting) {
                Serial.println("Canceling pairing...");
                keyboard.cancelPairing();
            } else {
                keyboard.startPairing(30000);
            }
        } else if (cmd == 'u' || cmd == 'U') {
            Serial.println("Unpairing all saved keyboards...");
            keyboard.requestUnpair();
        }
    }

    BleKbdHost::State state;
    if (keyboard.pollStateChange(state)) {
        printState(state);
        if (state == BleKbdHost::State::Connected || state == BleKbdHost::State::Idle) {
            printPairedDevices();
        }
    }

    // Prompt 6-digit passcode when requested during pairing
    uint32_t passcode = 0;
    if (keyboard.pollPasscode(passcode)) {
        Serial.printf("  [Passcode] Type %06lu on your keyboard and press Enter\n",
                      (unsigned long)passcode);
    }

    BleKbdHost::KeyEvent ev;
    while (keyboard.pollEvent(ev)) {
        if (ev.ascii != 0) {
            Serial.print(ev.ascii);
        }
    }

    delay(10);
}
