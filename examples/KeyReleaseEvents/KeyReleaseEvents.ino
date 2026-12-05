/*
 * KeyReleaseEvents.ino
 *
 * Demonstrates how to enable and handle key-up (release) events with BleKbdHost.
 *
 * Key takeaways for application developers:
 *   1. Call kbd.setKeyReleaseEvents(true) to receive key-up events (ev.pressed == false).
 *   2. Key-up events ALWAYS set ev.ascii = 0 (including Enter, Backspace, and Tab) so
 *      standard text-input checks (ev.ascii != 0) never print characters twice.
 *   3. Match released keys by physical identifier: ev.keycode (standard keys),
 *      ev.special (navigation/function/media keys), or ev.consumerCode (media keys)
 *      rather than ev.ascii, which would otherwise break if Shift changes mid-press.
 *
 * Serial Monitor commands (115200 baud):
 *   'p' : Start / cancel 30s pairing scan (or active passcode wait)
 *   'u' : Unpair (delete all saved bonds)
 *   'r' : Toggle setKeyReleaseEvents(true / false) at runtime
 *   'l' : Toggle keyboard layout (US / JIS)
 */

// Uncomment the next line on M5Stack Core2 in Arduino IDE to initialize power management:
// #define USE_M5UNIFIED
#ifdef USE_M5UNIFIED
#include <M5Unified.h>
#endif
#include <Arduino.h>
#include "BleKbdHost.h"

BleKbdHost kbd;

// --- Example: Tracking currently held keys for games, controllers, or emulators ---
struct HeldKeyTracker {
    static constexpr size_t MAX_HELD = 10;
    uint8_t keycodes[MAX_HELD] = {0};
    size_t count = 0;
    uint16_t consumerCode = 0;

    void update(const BleKbdHost::KeyEvent& ev) {
        if (ev.isConsumer()) {
            consumerCode = ev.pressed ? ev.consumerCode : 0;
            return;
        }
        if (ev.keycode == 0) return;

        if (ev.pressed) {
            for (size_t i = 0; i < count; i++) {
                if (keycodes[i] == ev.keycode) return; // Already tracked
            }
            if (count < MAX_HELD) {
                keycodes[count++] = ev.keycode;
            }
        } else {
            for (size_t i = 0; i < count; i++) {
                if (keycodes[i] == ev.keycode) {
                    // Remove and shift remaining keys left to preserve press order
                    for (size_t j = i + 1; j < count; j++) {
                        keycodes[j - 1] = keycodes[j];
                    }
                    count--;
                    break;
                }
            }
        }
    }

    void clear() {
        count = 0;
        consumerCode = 0;
    }

    void printToSerial() const {
        Serial.print("Held: ");
        if (count == 0 && consumerCode == 0) {
            Serial.print("(none)");
            return;
        }
        Serial.print("[");
        for (size_t i = 0; i < count; i++) {
            if (i > 0) Serial.print(" ");
            Serial.printf("0x%02X", keycodes[i]);
        }
        if (consumerCode != 0) {
            if (count > 0) Serial.print(" ");
            Serial.printf("Consumer:0x%04X", consumerCode);
        }
        Serial.print("]");
    }
};

HeldKeyTracker tracker;

const char* stateToStr(BleKbdHost::State st) {
    switch (st) {
        case BleKbdHost::State::Idle:             return "Idle";
        case BleKbdHost::State::WaitingReconnect: return "WaitingReconnect";
        case BleKbdHost::State::PairingScan:      return "PairingScan";
        case BleKbdHost::State::Connecting:       return "Connecting";
        case BleKbdHost::State::Connected:        return "Connected";
    }
    return "Unknown";
}

const char* specialToStr(BleKbdHost::SpecialKey sp) {
    using SK = BleKbdHost::SpecialKey;
    switch (sp) {
        case SK::None:       return "None";
        case SK::Enter:      return "Enter";
        case SK::Backspace:  return "Backspace";
        case SK::Tab:        return "Tab";
        case SK::Escape:     return "Escape";
        case SK::Delete:     return "Delete";
        case SK::Right:      return "Right";
        case SK::Left:       return "Left";
        case SK::Down:       return "Down";
        case SK::Up:         return "Up";
        case SK::NumLock:    return "NumLock";
        case SK::VolumeMute: return "VolumeMute";
        case SK::VolumeUp:   return "VolumeUp";
        case SK::VolumeDown: return "VolumeDown";
        case SK::Calculator: return "Calculator";
        default:             return "OtherSpecial";
    }
}

void printAsciiField(char c) {
    if (c == 0)         Serial.print("0x00 (none)");
    else if (c == '\n') Serial.print("0x0A ('\\n')");
    else if (c == '\b') Serial.print("0x08 ('\\b')");
    else if (c == '\t') Serial.print("0x09 ('\\t')");
    else if (c >= 0x20 && c <= 0x7E) Serial.printf("0x%02X ('%c') ", (uint8_t)c, c);
    else                Serial.printf("0x%02X       ", (uint8_t)c);
}

void handleSerialCommands() {
    while (Serial.available() > 0) {
        char cmd = (char)Serial.read();
        if (cmd == 'p' || cmd == 'P') {
            BleKbdHost::State cur = kbd.getState();
            if (cur == BleKbdHost::State::PairingScan || cur == BleKbdHost::State::Connecting) {
                Serial.println("[Cmd] Canceling pairing...");
                kbd.cancelPairing();
            } else {
                kbd.startPairing(30000);
            }
        } else if (cmd == 'u' || cmd == 'U') {
            Serial.println("[Cmd] Unpairing all saved keyboards...");
            kbd.requestUnpair();
        } else if (cmd == 'r' || cmd == 'R') {
            bool next = !kbd.getKeyReleaseEvents();
            kbd.setKeyReleaseEvents(next);
            if (!next) tracker.clear();
            Serial.printf("[Cmd] KeyReleaseEvents = %s\n", next ? "ENABLED" : "DISABLED");
        } else if (cmd == 'l' || cmd == 'L') {
            auto next = (kbd.getLayout() == BleKbdHost::Layout::US)
                            ? BleKbdHost::Layout::JIS
                            : BleKbdHost::Layout::US;
            kbd.setLayout(next);
            Serial.printf("[Cmd] Layout = %s\n", (next == BleKbdHost::Layout::US) ? "US" : "JIS");
        }
    }
}

void setup() {
#ifdef USE_M5UNIFIED
    // Initialize power management (mutes speaker noise on Core2) and show banner
    auto cfg = M5.config();
    M5.begin(cfg);
    M5.Display.setTextSize(2);
    M5.Display.println("BleKbdHost");
    M5.Display.println("KeyRelease\n");
    M5.Display.println("Open Serial Monitor");
    M5.Display.println("(115200 bps)");
#endif

    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=== BleKbdHost KeyReleaseEvents Example ===");
    Serial.println("Commands: [p] Pair/Cancel  [u] Unpair  [r] Toggle Release  [l] US/JIS");

    // Enable 6-digit passcode prompt on Serial Monitor and opt in to key-up events
    kbd.setPasscodePairing(true);
    kbd.setKeyReleaseEvents(true);
    kbd.begin("ESP32-BleHost");

    Serial.printf("Saved keyboards (%d), KeyReleaseEvents: %s\n",
                  kbd.getPairedCount(),
                  kbd.getKeyReleaseEvents() ? "ENABLED" : "DISABLED");

    if (!kbd.hasSavedBond()) {
        kbd.startPairing(30000);
    }
}

void loop() {
    handleSerialCommands();

    // 1. Monitor BLE connection state changes
    BleKbdHost::State st;
    if (kbd.pollStateChange(st)) {
        if (st == BleKbdHost::State::Connected) {
            Serial.printf("[State] Connected to: %s (Saved: %d)\n",
                          kbd.getDeviceName(), kbd.getPairedCount());
        } else if (st == BleKbdHost::State::PairingScan) {
            Serial.printf("[State] PairingScan (%lus)... (Send 'p' to cancel)\n",
                          (unsigned long)kbd.getPairingRemainingSec());
        } else {
            Serial.printf("[State] %s (Saved: %d)\n",
                          stateToStr(st), kbd.getPairedCount());
        }
    }

    // 2. Prompt 6-digit passcode when requested during pairing
    uint32_t passcode = 0;
    if (kbd.pollPasscode(passcode)) {
        Serial.printf("  [Passcode] Type %06lu on your keyboard and press Enter\n",
                      (unsigned long)passcode);
    }

    // 3. Process both key-down and key-up events from the unified queue
    BleKbdHost::KeyEvent ev;
    while (kbd.pollEvent(ev)) {
        // Pattern A: Physical key state tracking (uses keycode / consumerCode)
        if (kbd.getKeyReleaseEvents()) {
            tracker.update(ev);
        }

        // Pattern B: Detailed event log (note: ev.ascii != 0 only fires on DOWN)
        Serial.printf("[%s] ", ev.pressed ? "DOWN" : "UP  ");
        if (ev.isConsumer()) {
            Serial.printf("consumer=0x%04X special=%s(%u) ascii=",
                          ev.consumerCode, specialToStr(ev.special), (unsigned)ev.special);
        } else {
            Serial.printf("key=0x%02X mod=0x%02X special=%s(%u) ascii=",
                          ev.keycode, ev.modifier, specialToStr(ev.special), (unsigned)ev.special);
        }
        printAsciiField(ev.ascii);

        if (kbd.getKeyReleaseEvents()) {
            Serial.print("  | ");
            tracker.printToSerial();
        }
        Serial.println();
    }

    delay(5);
}
