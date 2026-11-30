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

const char* specialKeyName(BleKbdHost::SpecialKey sp) {
    switch (sp) {
        case BleKbdHost::SpecialKey::Enter:          return "Enter";
        case BleKbdHost::SpecialKey::Backspace:      return "Backspace";
        case BleKbdHost::SpecialKey::Tab:            return "Tab";
        case BleKbdHost::SpecialKey::Escape:         return "Escape";
        case BleKbdHost::SpecialKey::Delete:         return "Delete";
        case BleKbdHost::SpecialKey::Right:          return "Right";
        case BleKbdHost::SpecialKey::Left:           return "Left";
        case BleKbdHost::SpecialKey::Down:           return "Down";
        case BleKbdHost::SpecialKey::Up:             return "Up";
        case BleKbdHost::SpecialKey::CapsLock:       return "CapsLock";
        case BleKbdHost::SpecialKey::F1:             return "F1";
        case BleKbdHost::SpecialKey::F2:             return "F2";
        case BleKbdHost::SpecialKey::F3:             return "F3";
        case BleKbdHost::SpecialKey::F4:             return "F4";
        case BleKbdHost::SpecialKey::F5:             return "F5";
        case BleKbdHost::SpecialKey::F6:             return "F6";
        case BleKbdHost::SpecialKey::F7:             return "F7";
        case BleKbdHost::SpecialKey::F8:             return "F8";
        case BleKbdHost::SpecialKey::F9:             return "F9";
        case BleKbdHost::SpecialKey::F10:            return "F10";
        case BleKbdHost::SpecialKey::F11:            return "F11";
        case BleKbdHost::SpecialKey::F12:            return "F12";
        case BleKbdHost::SpecialKey::PrintScreen:    return "PrintScreen";
        case BleKbdHost::SpecialKey::ScrollLock:     return "ScrollLock";
        case BleKbdHost::SpecialKey::Pause:          return "Pause";
        case BleKbdHost::SpecialKey::Insert:         return "Insert";
        case BleKbdHost::SpecialKey::Home:           return "Home";
        case BleKbdHost::SpecialKey::PageUp:         return "PageUp";
        case BleKbdHost::SpecialKey::End:            return "End";
        case BleKbdHost::SpecialKey::PageDown:       return "PageDown";
        case BleKbdHost::SpecialKey::BrightnessUp:   return "BrightUp";
        case BleKbdHost::SpecialKey::BrightnessDown: return "BrightDown";
        case BleKbdHost::SpecialKey::MediaNext:      return "MediaNext";
        case BleKbdHost::SpecialKey::MediaPrev:      return "MediaPrev";
        case BleKbdHost::SpecialKey::MediaStop:      return "MediaStop";
        case BleKbdHost::SpecialKey::MediaPlayPause: return "PlayPause";
        case BleKbdHost::SpecialKey::VolumeMute:     return "VolMute";
        case BleKbdHost::SpecialKey::VolumeUp:       return "VolUp";
        case BleKbdHost::SpecialKey::VolumeDown:     return "VolDown";
        case BleKbdHost::SpecialKey::AcSearch:       return "AcSearch";
        case BleKbdHost::SpecialKey::AcHome:         return "AcHome";
        case BleKbdHost::SpecialKey::AcBack:         return "AcBack";
        case BleKbdHost::SpecialKey::AcForward:      return "AcForward";
        case BleKbdHost::SpecialKey::Power:            return "Power";
        case BleKbdHost::SpecialKey::HankakuZenkaku:   return "HanZen";
        case BleKbdHost::SpecialKey::Muhenkan:         return "Muhenkan";
        case BleKbdHost::SpecialKey::Henkan:           return "Henkan";
        case BleKbdHost::SpecialKey::KatakanaHiragana: return "KanaHira";
        case BleKbdHost::SpecialKey::Kana:             return "Kana";
        case BleKbdHost::SpecialKey::Eisu:             return "Eisu";        
        default:                                     return "None";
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
        case BleKbdHost::State::Connecting:
            bgColor = TFT_ORANGE;
            label = "KB: CONNECTING...";
            break;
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
    M5.Display.setTextSize(1);
    M5.Display.setTextColor(TFT_YELLOW, TFT_NAVY);
    M5.Display.drawString(String("Layout: ") + layoutStr + "  [BtnA:Switch  BtnB:Clear]", 8, 32);

    if (!ev) {
        M5.Display.setTextSize(2);
        M5.Display.setTextColor(TFT_LIGHTGREY, TFT_NAVY);
        M5.Display.drawString("Press any key...", 8, 54);
        return;
    }

    // Show decoded char or special key name
    String charDisp;
    uint16_t outColor = TFT_GREEN;
    if (ev->ascii >= 0x20 && ev->ascii <= 0x7E) {
        charDisp = String("'") + ev->ascii + "' (0x" + String((uint8_t)ev->ascii, HEX) + ")";
    } else if (ev->special != BleKbdHost::SpecialKey::None) {
        charDisp = String("[") + specialKeyName(ev->special) + "]";
        outColor = TFT_CYAN;
    } else if (ev->ascii != 0) {
        charDisp = String("CTRL (0x") + String((uint8_t)ev->ascii, HEX) + ")";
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

void clearTypingArea() {
    M5.Display.fillRect(0, 100, 320, 140, TFT_BLACK);
    M5.Display.setCursor(0, 102);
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
    Serial.println("\n=== BleKbdHost Full Key Verification ===");
    Serial.println("Layout | Source      | Mod    | Special        | ASCII");

    auto cfg = M5.config();
    M5.begin(cfg);

    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.setScrollRect(0, 100, 320, 140);
    M5.Display.setTextScroll(true);

    keyboard.setLayout(BleKbdHost::Layout::US);
    keyboard.setRawReportCallback(onRawHidReport);
    keyboard.begin();

    drawTopBar(keyboard.getState());
    drawInspector(nullptr);
    clearTypingArea();
}

void loop() {
    M5.update();

    // Tap top bar to start/cancel pairing
    auto touch = M5.Touch.getDetail();
    if (touch.wasPressed() && touch.y < 28) {
        if (keyboard.getState() == BleKbdHost::State::PairingScan) {
            keyboard.cancelPairing();
        } else if (!keyboard.isConnected()) {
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

    // BtnC hold (1.5s): Unpair all
    if (M5.BtnC.pressedFor(1500)) {
        keyboard.requestUnpair();
        delay(300);
    }

    // Update top status bar
    BleKbdHost::State st;
    if (keyboard.pollStateChange(st)) {
        drawTopBar(st);
    } else if (keyboard.getState() == BleKbdHost::State::PairingScan) {
        uint32_t sec = keyboard.getPairingRemainingSec();
        if (sec != lastShownSec) {
            drawTopBar(BleKbdHost::State::PairingScan);
        }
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
        bool isUnmapped = (ev.ascii == 0 && ev.special == BleKbdHost::SpecialKey::None);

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
