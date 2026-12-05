#include <M5Unified.h>
#include "BleKbdHost.h"

BleKbdHost keyboard;
uint32_t lastShownSec = 0;

void drawKeyboardBadge(BleKbdHost::State state) {
    int curX = M5.Display.getCursorX();
    int curY = M5.Display.getCursorY();
    
    uint16_t bgColor = TFT_DARKGREY;
    String label;
    
    switch (state) {
    case BleKbdHost::State::Idle:
        bgColor = TFT_DARKGREY;
        label = "KB: NONE [TAP TO PAIR]";
        break;
    case BleKbdHost::State::WaitingReconnect:
        bgColor = TFT_NAVY;
        label = "KB: STANDBY [TAP:NEW]";
        break;
    case BleKbdHost::State::PairingScan:
        bgColor = TFT_ORANGE;
        lastShownSec = keyboard.getPairingRemainingSec();
        label = String("PAIRING (") + lastShownSec + "s) [TAP:STOP]";
        break;
    case BleKbdHost::State::Connecting: {
        uint32_t passcode = 0;
        if (keyboard.getActivePasscode(passcode)) {
            bgColor = TFT_MAGENTA;
            char buf[32];
            snprintf(buf, sizeof(buf), "PASSCODE: %06lu [Enter]", (unsigned long)passcode);
            label = buf;
        } else {
            bgColor = TFT_ORANGE;
            label = "KB: CONNECTING...";
        }
        break;
    }
    case BleKbdHost::State::Connected:
        bgColor = TFT_DARKGREEN;
        label = String("KB: ") + keyboard.getDeviceName();
        break;
    }
    
    M5.Display.fillRect(0, 0, 320, 26, bgColor);
    M5.Display.setTextColor(TFT_WHITE, bgColor);
    M5.Display.setTextSize(2);
    M5.Display.drawString(label, 6, 5);
    
    M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
    M5.Display.setCursor(curX, (curY < 30) ? 30 : curY);
}

void drawPairedList() {
    int curX = M5.Display.getCursorX();
    int curY = M5.Display.getCursorY();

    M5.Display.fillRect(0, 168, 320, 72, TFT_BLACK);
    M5.Display.drawFastHLine(0, 168, 320, TFT_DARKGREY);

    int count = keyboard.getPairedCount();
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_CYAN, TFT_BLACK);
    M5.Display.drawString(String("SAVED KEYBOARDS (") + count + ")  [Hold BtnC: Clear]", 6, 172);

    M5.Display.setTextSize(2);
    if (count == 0) {
        M5.Display.setTextColor(TFT_DARKGREY, TFT_BLACK);
        M5.Display.drawString("  (No saved devices)", 6, 190);
    } else {
        int showCount = (count > 3) ? 3 : count;
        for (int i = 0; i < showCount; i++) {
            BleKbdHost::PairedDevice dev;
            if (keyboard.getPairedDevice(i, dev)) {
                const char* dispName = (dev.name[0] != '\0') ? dev.name : dev.address;
                String line = String(dev.connected ? "* " : "  ") + (i + 1) + ":" + dispName;
                M5.Display.setTextColor(dev.connected ? TFT_GREEN : TFT_LIGHTGREY, TFT_BLACK);
                M5.Display.drawString(line, 6, 184 + i * 18);
            }
        }
    }

    M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
    M5.Display.setCursor(curX, (curY < 30) ? 30 : curY);
}

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== ESP32 Keyboard Host Boot ===");
    
    auto cfg = M5.config();
    M5.begin(cfg);

    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setTextSize(2);
    M5.Display.setScrollRect(0, 30, 320, 136); // Restrict auto-scroll to center area only
    M5.Display.setTextScroll(true);
    M5.Display.setCursor(0, 30);
    
    // Uncomment for JIS (Japanese) keyboards:
    // keyboard.setLayout(BleKbdHost::Layout::JIS);

    // Enable 6-digit passcode display for keyboards that require PIN entry (e.g., Logitech)
    keyboard.setPasscodePairing(true);
    keyboard.begin();
}

void loop() {
    M5.update();

    // 1. Tap the top status bar (y < 30) to start or cancel pairing (including passcode wait)
    auto touch = M5.Touch.getDetail();
    if (touch.wasPressed() && touch.y < 30) {
        BleKbdHost::State cur = keyboard.getState();
        if (cur == BleKbdHost::State::PairingScan || cur == BleKbdHost::State::Connecting) {
            keyboard.cancelPairing();
        } else if (cur != BleKbdHost::State::Connected) {
            keyboard.startPairing(30000); // Accept new pairing for 30 seconds
        }
    }
    
    // 2. Hold BtnC (bottom-right) for 1.5s to clear all saved bonds
    if (M5.BtnC.pressedFor(1500)) {
        keyboard.requestUnpair();
        delay(300);
    }
    
    // 3. Redraw status bar and saved device list on state changes
    BleKbdHost::State st;
    if (keyboard.pollStateChange(st)) {
        drawKeyboardBadge(st);
        drawPairedList();
    } else if (keyboard.getState() == BleKbdHost::State::PairingScan) {
        uint32_t sec = keyboard.getPairingRemainingSec();
        if (sec != lastShownSec) {
            drawKeyboardBadge(BleKbdHost::State::PairingScan);
        }
    }

    // 4. Display 6-digit passcode prompt when requested by keyboard
    uint32_t passcode = 0;
    if (keyboard.pollPasscode(passcode)) {
        Serial.printf("  [Passcode] Type %06lu on your keyboard and press Enter\n",
                      (unsigned long)passcode);
        drawKeyboardBadge(keyboard.getState());
    }

    // 5. Print received key characters inside the center scroll area
    BleKbdHost::KeyEvent ev;
    while (keyboard.pollEvent(ev)) {
        if (ev.ascii != 0) {
            M5.Display.print(ev.ascii);
        }
    }
    
    delay(10);
}
