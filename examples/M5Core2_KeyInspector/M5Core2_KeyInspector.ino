#include <M5Unified.h>
#include "BleKbdHost.h"

BleKbdHost keyboard;
uint32_t lastShownSec = 0;

struct UnmappedEntry {
    bool isConsumer;
    uint16_t code;
};
UnmappedEntry unmappedList[32];
size_t unmappedCount = 0;

void recordUnmapped(bool isConsumer, uint16_t code) {
    for (size_t i = 0; i < unmappedCount; i++) {
        if (unmappedList[i].isConsumer == isConsumer && unmappedList[i].code == code) {
            return;
        }
    }
    if (unmappedCount < 32) {
        unmappedList[unmappedCount++] = {isConsumer, code};
    }
}

const char* errorName(BleKbdHost::Error err) {
    switch (err) {
        case BleKbdHost::Error::None:            return "None";
        case BleKbdHost::Error::PairingTimeout:  return "PairingTimeout";
        case BleKbdHost::Error::ConnectFailed:   return "ConnectFailed";
        case BleKbdHost::Error::AuthFailed:      return "AuthFailed";
        case BleKbdHost::Error::NoHidService:    return "NoHidService";
        case BleKbdHost::Error::SubscribeFailed: return "SubscribeFailed";
        default:                                 return "Unknown";
    }
}

const char* specialKeyName(BleKbdHost::SpecialKey sp) {
    switch (sp) {
        case BleKbdHost::SpecialKey::Enter:            return "Enter";
        case BleKbdHost::SpecialKey::Backspace:        return "Backspace";
        case BleKbdHost::SpecialKey::Tab:              return "Tab";
        case BleKbdHost::SpecialKey::Escape:           return "Escape";
        case BleKbdHost::SpecialKey::Delete:           return "Delete";
        case BleKbdHost::SpecialKey::Right:            return "Right";
        case BleKbdHost::SpecialKey::Left:             return "Left";
        case BleKbdHost::SpecialKey::Down:             return "Down";
        case BleKbdHost::SpecialKey::Up:               return "Up";
        case BleKbdHost::SpecialKey::CapsLock:         return "CapsLock";
        case BleKbdHost::SpecialKey::NumLock:          return "NumLock";
        case BleKbdHost::SpecialKey::F1:               return "F1";
        case BleKbdHost::SpecialKey::F2:               return "F2";
        case BleKbdHost::SpecialKey::F3:               return "F3";
        case BleKbdHost::SpecialKey::F4:               return "F4";
        case BleKbdHost::SpecialKey::F5:               return "F5";
        case BleKbdHost::SpecialKey::F6:               return "F6";
        case BleKbdHost::SpecialKey::F7:               return "F7";
        case BleKbdHost::SpecialKey::F8:               return "F8";
        case BleKbdHost::SpecialKey::F9:               return "F9";
        case BleKbdHost::SpecialKey::F10:              return "F10";
        case BleKbdHost::SpecialKey::F11:              return "F11";
        case BleKbdHost::SpecialKey::F12:              return "F12";
        case BleKbdHost::SpecialKey::PrintScreen:      return "PrintScreen";
        case BleKbdHost::SpecialKey::ScrollLock:       return "ScrollLock";
        case BleKbdHost::SpecialKey::Pause:            return "Pause";
        case BleKbdHost::SpecialKey::Insert:           return "Insert";
        case BleKbdHost::SpecialKey::Home:             return "Home";
        case BleKbdHost::SpecialKey::PageUp:           return "PageUp";
        case BleKbdHost::SpecialKey::End:              return "End";
        case BleKbdHost::SpecialKey::PageDown:         return "PageDown";
        case BleKbdHost::SpecialKey::BrightnessUp:     return "BrightUp";
        case BleKbdHost::SpecialKey::BrightnessDown:   return "BrightDown";
        case BleKbdHost::SpecialKey::MediaNext:        return "MediaNext";
        case BleKbdHost::SpecialKey::MediaPrev:        return "MediaPrev";
        case BleKbdHost::SpecialKey::MediaStop:        return "MediaStop";
        case BleKbdHost::SpecialKey::MediaPlayPause:   return "PlayPause";
        case BleKbdHost::SpecialKey::VolumeMute:       return "VolMute";
        case BleKbdHost::SpecialKey::VolumeUp:         return "VolUp";
        case BleKbdHost::SpecialKey::VolumeDown:       return "VolDown";
        case BleKbdHost::SpecialKey::Calculator:       return "Calculator";
        case BleKbdHost::SpecialKey::AcSearch:         return "AcSearch";
        case BleKbdHost::SpecialKey::AcHome:           return "AcHome";
        case BleKbdHost::SpecialKey::AcBack:           return "AcBack";
        case BleKbdHost::SpecialKey::AcForward:        return "AcForward";
        case BleKbdHost::SpecialKey::AcShowAllWindows: return "ShowAllWin";
        case BleKbdHost::SpecialKey::Power:            return "Power";
        case BleKbdHost::SpecialKey::HankakuZenkaku:   return "HanZen";
        case BleKbdHost::SpecialKey::Muhenkan:         return "Muhenkan";
        case BleKbdHost::SpecialKey::Henkan:           return "Henkan";
        case BleKbdHost::SpecialKey::KatakanaHiragana: return "KanaHira";
        case BleKbdHost::SpecialKey::Kana:             return "Kana";
        case BleKbdHost::SpecialKey::Eisu:             return "Eisu";
        default:                                       return "None";
    }
}

void drawTopBar(BleKbdHost::State state) {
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
}

void drawInspector(const BleKbdHost::KeyEvent* ev) {
    // Upper inspector box (y = 28..96)
    M5.Display.fillRect(0, 28, 320, 68, TFT_NAVY);
    M5.Display.drawRect(0, 28, 320, 68, TFT_CYAN);

    const char* layoutStr = (keyboard.getLayout() == BleKbdHost::Layout::JIS) ? "JIS" : "US";
    const char* numStr    = keyboard.getNumLock() ? "ON" : "OFF";
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_YELLOW, TFT_NAVY);
    M5.Display.drawString(String("Layout: ") + layoutStr + "   NumLock: " + numStr, 8, 32);

    if (!ev) {
        M5.Display.setTextSize(2);
        M5.Display.setTextColor(TFT_LIGHTGREY, TFT_NAVY);
        M5.Display.drawString("Press any key...", 8, 54);
        return;
    }

    // Show decoded char or special key name
    String charDisp;
    uint16_t outColor = TFT_GREEN;
    bool isNoOpNum5 = (!ev->isConsumer() && ev->keycode == 0x5D && !keyboard.getNumLock());

    if (ev->ascii >= 0x20 && ev->ascii <= 0x7E) {
        charDisp = String("'") + ev->ascii + "' (0x" + String((uint8_t)ev->ascii, HEX) + ")";
    } else if (ev->special != BleKbdHost::SpecialKey::None) {
        charDisp = String("[") + specialKeyName(ev->special) + "]";
        outColor = TFT_CYAN;
    } else if (ev->ascii != 0) {
        charDisp = String("CTRL (0x") + String((uint8_t)ev->ascii, HEX) + ")";
    } else if (isNoOpNum5) {
        charDisp = "(Num5: no-op)";
        outColor = TFT_LIGHTGREY;
    } else {
        charDisp = "(unmapped)";
        outColor = TFT_ORANGE;
    }

    M5.Display.setTextSize(2);
    M5.Display.setTextColor(outColor, TFT_NAVY);
    M5.Display.drawString(String("Out: ") + charDisp, 8, 48);

    // Show raw HID Usage ID, Modifier flags, and SpecialKey
    String modStr = "";
    if (ev->shiftPressed()) modStr += "S";
    if (ev->ctrlPressed())  modStr += "C";
    if (ev->altPressed())   modStr += "A";
    if (ev->guiPressed())   modStr += "G";
    if (modStr.isEmpty())   modStr = "-";

    char rawBuf[64];
    if (ev->isConsumer()) {
        snprintf(rawBuf, sizeof(rawBuf), "Cons:0x%04X Sp:%s",
                 ev->consumerCode, specialKeyName(ev->special));
    } else {
        snprintf(rawBuf, sizeof(rawBuf), "Code:0x%02X Mod:%s Sp:%s",
                 ev->keycode, modStr.c_str(), specialKeyName(ev->special));
    }
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_WHITE, TFT_NAVY);
    M5.Display.drawString(rawBuf, 8, 76);
}

// BtnC state: 0 = Idle ("Unpair"), 1 = Holding ("Hold.."), 2 = Triggered ("Done!")
void drawBottomBar(int btnCState = 0) {
    const int y = 218;
    const int h = 22;
    M5.Display.fillRect(0, y - 2, 320, h + 2, TFT_BLACK);

    auto drawTab = [&](int x, int w, const char* text, uint16_t bg, uint16_t fg) {
        M5.Display.fillRoundRect(x, y, w, h, 4, bg);
        M5.Display.drawRoundRect(x, y, w, h, 4, TFT_LIGHTGREY);
        M5.Display.setTextDatum(MC_DATUM);
        M5.Display.setTextSize(2);
        M5.Display.setTextColor(fg, bg);
        M5.Display.drawString(text, x + w / 2, y + h / 2);
    };

    const char* btnALabel = (keyboard.getLayout() == BleKbdHost::Layout::JIS) ? "JIS->US" : "US->JIS";
    drawTab(2,   104, btnALabel, TFT_DARKGREY, TFT_WHITE);
    drawTab(108, 104, "Clear",   TFT_DARKGREY, TFT_WHITE);

    if (btnCState == 1) {
        drawTab(214, 104, "Hold..", TFT_ORANGE, TFT_BLACK);
    } else if (btnCState == 2) {
        drawTab(214, 104, "Done!",  TFT_RED,    TFT_WHITE);
    } else {
        drawTab(214, 104, "Unpair", TFT_MAROON, TFT_WHITE);
    }

    // Restore default top-left datum for other draw functions
    M5.Display.setTextDatum(TL_DATUM);
}

void clearTypingArea() {
    M5.Display.fillRect(0, 100, 320, 116, TFT_BLACK);
    M5.Display.setCursor(0, 102);
}

void onDebugLog(const char* msg) {
    Serial.println(msg);
}

void onRawHidReport(uint16_t handle, const uint8_t* data, size_t len) {
    Serial.printf("[RAW] handle=0x%04X len=%2u data:", handle, (unsigned)len);
    for (size_t i = 0; i < len; i++) {
        Serial.printf(" %02X", data[i]);
    }
    Serial.println();
}

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("\n=== BleKbdHost Full Key & BLE/HID Inspector ===");
    Serial.println("Controls: TopBar=Pair/Stop | BtnA=US/JIS | BtnB=Unmapped Summary | BtnC(1.5s)=Unpair");
    Serial.println("--------------------------------------------------------------------------------");

    auto cfg = M5.config();
    M5.begin(cfg);

    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setScrollRect(0, 100, 320, 116); // Leave y=216..239 for bottom button bar
    M5.Display.setTextScroll(true);

    keyboard.setLayout(BleKbdHost::Layout::US);
    keyboard.setDebugLogCallback(onDebugLog);
    keyboard.setRawReportCallback(onRawHidReport);
    keyboard.setPasscodePairing(true);
    keyboard.begin();

    drawTopBar(keyboard.getState());
    drawInspector(nullptr);
    clearTypingArea();
    drawBottomBar();
}

void loop() {
    M5.update();

    // Tap top bar to start/cancel pairing (also cancels active passcode wait)
    auto touch = M5.Touch.getDetail();
    if (touch.wasPressed() && touch.y < 28) {
        BleKbdHost::State cur = keyboard.getState();
        if (cur == BleKbdHost::State::PairingScan || cur == BleKbdHost::State::Connecting) {
            keyboard.cancelPairing();
        } else if (cur != BleKbdHost::State::Connected) {
            keyboard.startPairing(30000);
        }
    }

    // BtnA: Toggle US / JIS layout
    if (M5.BtnA.wasPressed()) {
        auto next = (keyboard.getLayout() == BleKbdHost::Layout::JIS)
                        ? BleKbdHost::Layout::US
                        : BleKbdHost::Layout::JIS;
        keyboard.setLayout(next);
        drawInspector(nullptr);
        drawBottomBar();
        Serial.printf("--- Switched Layout to %s ---\n",
                      next == BleKbdHost::Layout::JIS ? "JIS" : "US");
    }

    // BtnB: Clear lower typing area & print unmapped summary
    if (M5.BtnB.wasPressed()) {
        clearTypingArea();
        Serial.print("=== Unmapped Codes so far: ");
        if (unmappedCount == 0) {
            Serial.println("None ===");
        } else {
            for (size_t i = 0; i < unmappedCount; i++) {
                if (unmappedList[i].isConsumer) {
                    Serial.printf("Cons:0x%04X ", unmappedList[i].code);
                } else {
                    Serial.printf("Key:0x%02X ", unmappedList[i].code);
                }
            }
            Serial.println("===");
        }
    }

    // BtnC hold (1.5s): Unpair all with visual hold indicator
    static int lastBtnCState = 0;
    int curBtnCState = 0;
    if (M5.BtnC.isPressed()) {
        if (lastBtnCState == 2) {
            curBtnCState = 2; // Wait until finger is released
        } else if (M5.BtnC.pressedFor(1500)) {
            curBtnCState = 2;
            keyboard.requestUnpair();
        } else {
            curBtnCState = 1; // Show "Hold.." while pressing
        }
    }
    if (curBtnCState != lastBtnCState) {
        lastBtnCState = curBtnCState;
        drawBottomBar(curBtnCState);
    }

    // Update top status bar and log errors
    BleKbdHost::State st;
    if (keyboard.pollStateChange(st)) {
        drawTopBar(st);
        if (st == BleKbdHost::State::Connected) {
            Serial.println("Layout | Source      | Mod    | Special        | ASCII");
        } else if (keyboard.getLastError() != BleKbdHost::Error::None) {
            Serial.printf("[Error] LastError=%s\n", errorName(keyboard.getLastError()));
        }
    } else if (keyboard.getState() == BleKbdHost::State::PairingScan) {
        uint32_t sec = keyboard.getPairingRemainingSec();
        if (sec != lastShownSec) {
            drawTopBar(BleKbdHost::State::PairingScan);
        }
    }

    // Prompt 6-digit passcode when requested by keyboard
    uint32_t passcode = 0;
    if (keyboard.pollPasscode(passcode)) {
        Serial.printf("\n>>> [PASSCODE] Type %06lu on your keyboard and press Enter <<<\n\n",
                      (unsigned long)passcode);
        drawTopBar(keyboard.getState());
    }

    // Process and inspect every key event
    BleKbdHost::KeyEvent ev;
    while (keyboard.pollEvent(ev)) {
        int curX = M5.Display.getCursorX();
        int curY = M5.Display.getCursorY();
        drawInspector(&ev);
        M5.Display.setTextSize(2);
        M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
        M5.Display.setCursor(curX, (curY < 102) ? 102 : curY);

        if (ev.ascii != 0) {
            M5.Display.print(ev.ascii);
        }

        // Print detailed log to Serial Monitor
        const char* lay = (keyboard.getLayout() == BleKbdHost::Layout::JIS) ? "JIS" : "US ";
        bool isNoOpNum5 = (!ev.isConsumer() && ev.keycode == 0x5D && !keyboard.getNumLock());
        bool isUnmapped = (ev.ascii == 0 && ev.special == BleKbdHost::SpecialKey::None && !isNoOpNum5);

        if (ev.isConsumer()) {
            if (isUnmapped) {
                recordUnmapped(true, ev.consumerCode);
                Serial.printf("%s    | Cons:0x%04X | Mod:-- | <--- [UNMAPPED CONSUMER!]\n",
                              lay, ev.consumerCode);
            } else {
                Serial.printf("%s    | Cons:0x%04X | Mod:-- | Sp:%-14s | --\n",
                              lay, ev.consumerCode, specialKeyName(ev.special));
            }
        } else if (isUnmapped) {
            recordUnmapped(false, ev.keycode);
            Serial.printf("%s    | Key :0x%02X   | Mod:%02X | <--- [UNMAPPED KEY!]\n",
                          lay, ev.keycode, ev.modifier);
        } else {
            char ch = (ev.ascii >= 0x20 && ev.ascii <= 0x7E) ? ev.ascii : ' ';
            Serial.printf("%s    | Key :0x%02X   | Mod:%02X | Sp:%-14s | 0x%02X (%c)\n",
                          lay, ev.keycode, ev.modifier, specialKeyName(ev.special),
                          (uint8_t)ev.ascii, ch);
        }
    }

    delay(10);
}
