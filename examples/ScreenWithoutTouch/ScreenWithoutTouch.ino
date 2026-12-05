// Example for non-touch M5Stack boards (M5StickC, M5StickC Plus, M5Stack Basic/Gray/Fire)
// // Pair/unpair or switch layout via USB Serial ('p' / 'u' / 'l'), then use standalone with on-screen status badge.

#include <M5Unified.h>
#include <Arduino.h>
#include "BleKbdHost.h"

BleKbdHost keyboard;

void drawKeyboardBadge(BleKbdHost::State state) {
    int curX = M5.Display.getCursorX();
    int curY = M5.Display.getCursorY();
    
    uint16_t bgColor = TFT_DARKGREY;
    
    switch (state) {
    case BleKbdHost::State::Idle:
        bgColor = TFT_LIGHTGREY;
        break;
    case BleKbdHost::State::WaitingReconnect:
        bgColor = TFT_BLUE;
        break;
    case BleKbdHost::State::PairingScan:
        bgColor = TFT_ORANGE;
        break;
    case BleKbdHost::State::Connecting: {
        uint32_t passcode = 0;
        bgColor = keyboard.getActivePasscode(passcode) ? TFT_MAGENTA : TFT_YELLOW;
        break;
    }
    case BleKbdHost::State::Connected:
        bgColor = TFT_GREEN;
        break;
    }

    M5.Display.fillRect(0, 0, 26, 26, bgColor);

    M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
    M5.Display.setCursor(curX, (curY < 30) ? 30 : curY);
}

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
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setTextSize(2);
    M5.Display.setCursor(0, 30);
    M5.Display.println("BleKbdHost");

    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== BleKbdHost ScreenWithoutTouch Example ===");
    Serial.println("Commands: [p] Pair/Cancel  [u] Unpair  [l] US/JIS");

    // Optional: Use Japanese (JIS) layout instead of default US layout
    // keyboard.setLayout(BleKbdHost::Layout::JIS);

    // Enable 6-digit passcode prompt over USB Serial during initial pairing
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
    // Serial commands: 'p' to start/cancel pairing, 'u' to unpair saved bonds, 'l' to toggle US/JIS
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
        } else if (cmd == 'l' || cmd == 'L') {
            auto next = (keyboard.getLayout() == BleKbdHost::Layout::US)
                            ? BleKbdHost::Layout::JIS
                            : BleKbdHost::Layout::US;
            keyboard.setLayout(next);
            Serial.printf("[Cmd] Layout = %s\n", (next == BleKbdHost::Layout::US) ? "US" : "JIS");
        }
    }

    BleKbdHost::State state;
    if (keyboard.pollStateChange(state)) {
        printState(state);
        if (state == BleKbdHost::State::Connected || state == BleKbdHost::State::Idle) {
            printPairedDevices();
        }
        drawKeyboardBadge(state);
    }

    // Prompt 6-digit passcode over Serial (and turn badge magenta) when requested
    uint32_t passcode = 0;
    if (keyboard.pollPasscode(passcode)) {
        Serial.printf("  [Passcode] Type %06lu on your keyboard and press Enter\n",
                      (unsigned long)passcode);
        drawKeyboardBadge(keyboard.getState());
    }

    BleKbdHost::KeyEvent ev;
    while (keyboard.pollEvent(ev)) {
        if (ev.ascii != 0) {
            M5.Display.print(ev.ascii);
        }
    }

    delay(10);
}
