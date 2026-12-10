// M5_TypingBench.ino - Smooth 60fps typing benchmark for M5Unified boards (320x240+)
// Controls:
//   BtnA / [PAIR]  : Tap to start/cancel pairing, hold 2s to unpair
//   BtnB / [NEXT]  : Tap to switch sentence (or reset while typing)
//   BtnC / [US/JIS]: Tap (or press F12 on keyboard) to toggle US / JIS layout
//   Keyboard       : Esc = retry current sentence, Tab = next sentence

#include <M5Unified.h>
#include <Preferences.h>
#include <BleKbdHost.h>
#include <cctype>
#include <cmath>
#include <cstring>

BleKbdHost  keyboard;
Preferences prefs;
M5Canvas    bandCanvas(&M5.Display); // Reused 320x80 offscreen buffer for all 3 bands

struct PromptItem {
    const char* title;
    const char* text;
};

// Benchmark sentences (ASCII + C++ symbols for US/JIS layout verification)
constexpr PromptItem PROMPTS[] = {
    {"1. Pangram",   "The quick brown fox jumps over the lazy dog."},
    {"2. Pangram 2", "Sphinx of black quartz, judge my vow!"},
    {"3. BLE Prose", "Non-blocking BLE HID host keeps the main loop smooth at sixty frames per second."},
    {"4. C++ Code",  "while (kbd.pollEvent(ev)) { if (ev.pressed && ev.ascii) count++; }"},
    {"5. Symbols",   "Keymap check: (a + b) * [c - d] == {x / y}; \"JIS_US\" != '0' & 100%"}
};
constexpr int PROMPT_COUNT = sizeof(PROMPTS) / sizeof(PROMPTS[0]);

// UI geometry (320x240 split into three 320x80 bands)
constexpr int UI_W     = 320;
constexpr int UI_H     = 240;
constexpr int BAND_H   = 80;
constexpr int TOP_Y    = 0;
constexpr int LANE_Y   = 80;
constexpr int BOTTOM_Y = 160;
constexpr int TARGET_X = 84;
constexpr int CHAR_ADV = 26;

int g_offsetX = 0;
int g_offsetY = 0;

// Benchmark & scroll state
int      g_promptIdx       = 0;
size_t   g_cursor          = 0;
float    g_scrollPx        = 0.0f;
float    g_targetScrollPx  = 0.0f;
uint32_t g_lastAnimUs      = 0;
uint32_t g_flashErrorUntil = 0;
bool     g_wasFlashing     = false;
bool     g_finished        = false;
char     g_lastWrongChar   = 0;
bool     g_hintLayout      = false;
bool     g_hintCaps        = false;

// Metrics state
uint32_t g_startMs         = 0;
uint32_t g_endMs           = 0;
uint32_t g_correctKeys     = 0;
uint32_t g_errorKeys       = 0;
uint32_t g_rolloverCount   = 0;
int      g_heldKeyCount    = 0;
uint32_t g_keyDownUs[256]  = {0};
float    g_lastHoldMs      = 0.0f;
float    g_avgHoldMs       = 0.0f;
uint32_t g_holdSamples     = 0;

// BLE status & dirty flags
bool     g_hasPasscode     = false;
uint32_t g_passcode        = 0;
uint32_t g_lastPairRemSec  = 0;
bool     g_topDirty        = true;
bool     g_laneDirty       = true;
bool     g_bottomDirty     = true;

// Backlight auto-off in WaitingReconnect
constexpr uint32_t STANDBY_BL_TIMEOUT_MS = 10000; // Dim off after 10s in WaitingReconnect
bool     g_screenOff       = false;
uint8_t  g_savedBrightness = 128;
uint32_t g_standbySinceMs  = 0;

void wakeScreen(uint32_t nowMs) {
    g_standbySinceMs = nowMs; // Reset 10s countdown
    if (g_screenOff) {
        g_screenOff = false;
        M5.Display.wakeup();
        M5.Display.setBrightness(g_savedBrightness);
    }
}

void sleepScreen() {
    if (!g_screenOff) {
        g_screenOff = true;
        M5.Display.setBrightness(0);
        M5.Display.sleep();
    }
}

const char* currentText() {
    return PROMPTS[g_promptIdx].text;
}

const char* errorLabel(BleKbdHost::Error err) {
    switch (err) {
        case BleKbdHost::Error::PairingTimeout:  return "Timeout";
        case BleKbdHost::Error::ConnectFailed:   return "ConnFail";
        case BleKbdHost::Error::AuthFailed:      return "AuthFail";
        case BleKbdHost::Error::NoHidService:    return "NoHID";
        case BleKbdHost::Error::SubscribeFailed: return "SubFail";
        default:                                 return nullptr;
    }
}

// Detect symbols whose physical key positions differ between US and JIS keyboards
bool isLayoutSensitiveSymbol(char c) {
    return strchr("@^&*()_+=[]{}:;'\"\\|~`", c) != nullptr;
}

void resetSession() {
    g_cursor          = 0;
    g_scrollPx        = 0.0f;
    g_targetScrollPx  = 0.0f;
    g_finished        = false;
    g_lastWrongChar   = 0;
    g_hintLayout      = false;
    g_hintCaps        = false;
    g_startMs         = 0;
    g_endMs           = 0;
    g_correctKeys     = 0;
    g_errorKeys       = 0;
    g_rolloverCount   = 0;
    g_heldKeyCount    = 0;
    memset(g_keyDownUs, 0, sizeof(g_keyDownUs));
    g_lastHoldMs      = 0.0f;
    g_avgHoldMs       = 0.0f;
    g_holdSamples     = 0;
    g_topDirty        = true;
    g_laneDirty       = true;
    g_bottomDirty     = true;
}

float calcWpm(uint32_t nowMs) {
    if (g_startMs == 0 || g_correctKeys == 0) return 0.0f;
    uint32_t end = g_finished ? g_endMs : nowMs;
    if (end <= g_startMs) return 0.0f;
    float minutes = (end - g_startMs) / 60000.0f;
    if (minutes < 0.005f) return 0.0f;
    return (g_correctKeys / 5.0f) / minutes;
}

float calcAccuracy() {
    uint32_t total = g_correctKeys + g_errorKeys;
    if (total == 0) return 100.0f;
    return (100.0f * g_correctKeys) / total;
}

void drawTopBar() {
    bandCanvas.fillSprite(TFT_BLACK);
    bandCanvas.setTextDatum(textdatum_t::top_left);
    bandCanvas.setTextWrap(false);
    bandCanvas.setFont(&fonts::Font2);

    BleKbdHost::State st = keyboard.getState();
    const char* errStr = errorLabel(keyboard.getLastError());
    uint16_t stColor = (st == BleKbdHost::State::Connected)   ? TFT_GREEN :
                       (st == BleKbdHost::State::PairingScan) ? TFT_YELLOW : TFT_ORANGE;
    bandCanvas.setTextColor(stColor);

    char header[64];
    if (st == BleKbdHost::State::Connected) {
        snprintf(header, sizeof(header), "BLE: %s", keyboard.getDeviceName());
    } else if (st == BleKbdHost::State::PairingScan) {
        snprintf(header, sizeof(header), "Pairing (%lus)... Hold PAIR to unpair",
                 (unsigned long)keyboard.getPairingRemainingSec());
    } else if (st == BleKbdHost::State::Connecting) {
        snprintf(header, sizeof(header), "BLE: Connecting...");
    } else if (st == BleKbdHost::State::WaitingReconnect) {
        if (errStr) snprintf(header, sizeof(header), "BLE: WaitingReconnect (%s)", errStr);
        else        snprintf(header, sizeof(header), "BLE: WaitingReconnect");
    } else {
        if (errStr) snprintf(header, sizeof(header), "BLE: Idle (%s - Tap PAIR)", errStr);
        else        snprintf(header, sizeof(header), "BLE: Idle (Tap PAIR)");
    }
    bandCanvas.setCursor(8, 6);
    bandCanvas.print(header);

    // Prompt title & progress count
    const char* txt = currentText();
    size_t len = strlen(txt);
    bandCanvas.setTextColor(TFT_LIGHTGREY);
    bandCanvas.setCursor(8, 28);
    bandCanvas.printf("%s  (%u/%u)", PROMPTS[g_promptIdx].title, (unsigned)g_cursor, (unsigned)len);

    // Mismatch hint (US/JIS or CapsLock) or context preview window
    if (g_lastWrongChar != 0) {
        bandCanvas.setTextColor(TFT_ORANGE);
        bandCanvas.setCursor(8, 48);
        if (g_hintLayout) {
            const char* other = (keyboard.getLayout() == BleKbdHost::Layout::US) ? "JIS" : "US";
            bandCanvas.printf("Got '%c' -> Tap US/JIS button for %s?", g_lastWrongChar, other);
        } else if (g_hintCaps) {
            bandCanvas.printf("Got '%c' -> Check CapsLock / Shift", g_lastWrongChar);
        } else {
            bandCanvas.printf("Miss: got '%c', expected '%c'", g_lastWrongChar, txt[g_cursor]);
        }
    } else {
        size_t previewStart = (g_cursor > 14) ? (g_cursor - 14) : 0;
        char preview[44];
        strncpy(preview, txt + previewStart, 40);
        preview[40] = '\0';
        bandCanvas.setTextColor(TFT_DARKGREY);
        bandCanvas.setCursor(8, 48);
        bandCanvas.print(preview);
    }

    // Progress bar
    bandCanvas.drawRect(8, 68, 304, 6, TFT_DARKGREY);
    if (len > 0 && g_cursor > 0) {
        int fillW = (int)((302 * g_cursor) / len);
        bandCanvas.fillRect(9, 69, fillW, 4, g_finished ? TFT_GREEN : TFT_CYAN);
    }

    bandCanvas.pushSprite(g_offsetX, g_offsetY + TOP_Y);
    g_topDirty = false;
}

void drawLane(uint32_t nowMs) {
    uint16_t bg = (nowMs < g_flashErrorUntil) ? 0x3800 : 0x1082;
    bandCanvas.fillSprite(bg);
    bandCanvas.setTextDatum(textdatum_t::top_left);

    if (g_hasPasscode) {
        bandCanvas.setFont(&fonts::Font2);
        bandCanvas.setTextColor(TFT_YELLOW);
        bandCanvas.setCursor(12, 10);
        bandCanvas.print("Type passcode on keyboard + Enter:");
        bandCanvas.setFont(&fonts::FreeMonoBold18pt7b);
        bandCanvas.setTextColor(TFT_WHITE);
        bandCanvas.setCursor(82, 36);
        bandCanvas.printf("%06lu", (unsigned long)g_passcode);
        bandCanvas.pushSprite(g_offsetX, g_offsetY + LANE_Y);
        g_laneDirty = false;
        return;
    }

    if (g_finished) {
        bandCanvas.setFont(&fonts::FreeSansBold12pt7b);
        bandCanvas.setTextColor(TFT_GREEN);
        bandCanvas.setCursor(16, 16);
        bandCanvas.printf("DONE!  %.1f WPM", calcWpm(nowMs));
        bandCanvas.setFont(&fonts::Font2);
        bandCanvas.setTextColor(TFT_WHITE);
        bandCanvas.setCursor(16, 50);
        bandCanvas.print("Enter/Tab: next   Esc: retry");
        bandCanvas.pushSprite(g_offsetX, g_offsetY + LANE_Y);
        g_laneDirty = false;
        return;
    }

    // Target cursor box at fixed anchor X
    bandCanvas.fillRoundRect(TARGET_X - 3, 12, CHAR_ADV + 2, 56, 6, 0x2124);
    bandCanvas.drawRoundRect(TARGET_X - 3, 12, CHAR_ADV + 2, 56, 6, TFT_CYAN);

    // Scrolling text
    bandCanvas.setFont(&fonts::FreeMonoBold18pt7b);
    const char* txt = currentText();
    size_t len = strlen(txt);

    for (size_t i = 0; i < len; i++) {
        int drawX = TARGET_X + (int)std::lround((float)(i * CHAR_ADV) - g_scrollPx);
        if (drawX < -CHAR_ADV || drawX > UI_W + CHAR_ADV) continue;

        char ch = txt[i];
        if (i < g_cursor) {
            bandCanvas.setTextColor(0x5ACB);
        } else if (i == g_cursor) {
            bandCanvas.setTextColor(TFT_YELLOW);
        } else {
            bandCanvas.setTextColor(TFT_WHITE);
        }

        if (ch == ' ') {
            uint16_t barCol = (i == g_cursor) ? TFT_YELLOW : 0x4208;
            bandCanvas.fillRect(drawX + 3, 56, CHAR_ADV - 10, 4, barCol);
        } else {
            char buf[2] = {ch, '\0'};
            bandCanvas.drawString(buf, drawX + 1, 20);
        }
    }

    bandCanvas.pushSprite(g_offsetX, g_offsetY + LANE_Y);
    g_laneDirty = false;
}

void drawBottomStats(uint32_t nowMs) {
    bandCanvas.fillSprite(TFT_BLACK);
    bandCanvas.setTextDatum(textdatum_t::top_left);
    bandCanvas.setFont(&fonts::Font2);

    bandCanvas.setTextColor(TFT_WHITE);
    bandCanvas.setCursor(8, 6);
    bandCanvas.printf("WPM: %5.1f   Acc: %5.1f%%   Miss: %lu",
                      calcWpm(nowMs), calcAccuracy(), (unsigned long)g_errorKeys);

    bandCanvas.setTextColor(TFT_CYAN);
    bandCanvas.setCursor(8, 25);
    bandCanvas.printf("Hold: %4.0fms (avg %4.0fms)  Rollover: %lu",
                      g_lastHoldMs, g_avgHoldMs, (unsigned long)g_rolloverCount);

    auto drawSmallBtn = [](int x, const char* label, uint16_t border) {
        bandCanvas.fillRoundRect(x, 48, 96, 28, 5, 0x18E3);
        bandCanvas.drawRoundRect(x, 48, 96, 28, 5, border);
        bandCanvas.setTextColor(TFT_WHITE);
        bandCanvas.drawCenterString(label, x + 48, 54, &fonts::Font2);
    };

    bool scanning = (keyboard.getState() == BleKbdHost::State::PairingScan ||
                     keyboard.getState() == BleKbdHost::State::Connecting);
    bool typingActive = (g_cursor > 0 && !g_finished);
    drawSmallBtn(10,  scanning ? "CANCEL" : "PAIR",     TFT_ORANGE);
    drawSmallBtn(112, typingActive ? "RESET" : "NEXT",  TFT_CYAN);

    // Prominent layout button (bottom-right): large current mode label ("US" or "JIS")
    bool isJis = (keyboard.getLayout() == BleKbdHost::Layout::JIS);
    uint16_t layBg     = g_hintLayout ? 0x4200 : (isJis ? 0x0290 : 0x18E3);
    uint16_t layBorder = g_hintLayout ? TFT_YELLOW : (isJis ? TFT_CYAN : TFT_GREEN);
    bandCanvas.fillRoundRect(214, 46, 96, 30, 5, layBg);
    bandCanvas.drawRoundRect(214, 46, 96, 30, 5, layBorder);
    bandCanvas.setTextColor(g_hintLayout ? TFT_YELLOW : TFT_WHITE);
    bandCanvas.drawCenterString(isJis ? "JIS" : "US", 214 + 48, 49, &fonts::Font4);

    bandCanvas.pushSprite(g_offsetX, g_offsetY + BOTTOM_Y);
    g_bottomDirty = false;
}

void setAndSaveLayout(BleKbdHost::Layout layout) {
    keyboard.setLayout(layout);
    prefs.putUChar("layout", (layout == BleKbdHost::Layout::JIS) ? 1 : 0);
    g_hintLayout  = false;
    g_topDirty    = true;
    g_bottomDirty = true;
}

void actionToggleLayout() {
    auto next = (keyboard.getLayout() == BleKbdHost::Layout::US)
                    ? BleKbdHost::Layout::JIS
                    : BleKbdHost::Layout::US;
    setAndSaveLayout(next);
}

void handleKeyEvent(const BleKbdHost::KeyEvent& ev, uint32_t nowMs, uint32_t nowUs) {
    if (ev.isConsumer()) return;

    // Key-up: compute hold time
    if (!ev.pressed) {
        if (ev.keycode != 0 && g_keyDownUs[ev.keycode] != 0) {
            float holdMs = (nowUs - g_keyDownUs[ev.keycode]) / 1000.0f;
            g_keyDownUs[ev.keycode] = 0;
            if (g_heldKeyCount > 0) g_heldKeyCount--;

            if (holdMs >= 1.0f && holdMs < 2000.0f) {
                g_lastHoldMs = holdMs;
                g_holdSamples++;
                g_avgHoldMs += (holdMs - g_avgHoldMs) / (float)g_holdSamples;
                g_bottomDirty = true;
            }
        }
        return;
    }

    // Key-down: track N-key rollover & press timestamp
    if (ev.keycode != 0 && g_keyDownUs[ev.keycode] == 0) {
        if (g_heldKeyCount >= 1) {
            g_rolloverCount++;
        }
        g_keyDownUs[ev.keycode] = (nowUs != 0) ? nowUs : 1;
        g_heldKeyCount++;
    }

    if (ev.special == BleKbdHost::SpecialKey::Escape) {
        resetSession();
        return;
    }
    if (ev.special == BleKbdHost::SpecialKey::F12) {
        actionToggleLayout();
        return;
    }
    if (ev.special == BleKbdHost::SpecialKey::Tab ||
        (g_finished && ev.special == BleKbdHost::SpecialKey::Enter)) {
        g_promptIdx = (g_promptIdx + 1) % PROMPT_COUNT;
        resetSession();
        return;
    }

    if (g_finished || ev.ascii < 0x20 || ev.ascii > 0x7E) return;

    if (g_startMs == 0) {
        g_startMs = nowMs;
    }

    const char* txt = currentText();
    char expected = txt[g_cursor];

    if (ev.ascii == expected) {
        g_correctKeys++;
        g_cursor++;
        g_lastWrongChar  = 0;
        g_hintLayout     = false;
        g_hintCaps       = false;
        g_targetScrollPx = (float)(g_cursor * CHAR_ADV);
        if (txt[g_cursor] == '\0') {
            g_finished = true;
            g_endMs = nowMs;
        }
        g_topDirty = true;
    } else {
        g_errorKeys++;
        g_flashErrorUntil = nowMs + 140;
        g_lastWrongChar   = ev.ascii;
        g_hintCaps        = (std::isalpha((unsigned char)expected) &&
                             std::tolower((unsigned char)ev.ascii) == std::tolower((unsigned char)expected));
        g_hintLayout      = (!g_hintCaps &&
                             (isLayoutSensitiveSymbol(expected) || isLayoutSensitiveSymbol(ev.ascii) ||
                              ev.keycode == 0x87 || ev.keycode == 0x89));
        g_topDirty = true;
    }
    g_laneDirty   = true;
    g_bottomDirty = true;
}

void actionPairOrCancel() {
    BleKbdHost::State st = keyboard.getState();
    if (st == BleKbdHost::State::PairingScan || st == BleKbdHost::State::Connecting) {
        keyboard.cancelPairing();
    } else {
        keyboard.startPairing(30000);
    }
    g_topDirty    = true;
    g_bottomDirty = true;
}

void actionUnpair() {
    keyboard.requestUnpair();
    resetSession();
}

void actionNextOrReset() {
    if (g_cursor > 0 && !g_finished) {
        resetSession();
    } else {
        g_promptIdx = (g_promptIdx + 1) % PROMPT_COUNT;
        resetSession();
    }
}

int hitOnScreenButton(int screenX, int screenY) {
    int lx = screenX - g_offsetX;
    int ly = screenY - g_offsetY;
    if (ly < 204 || ly >= UI_H) return -1;
    if (lx >= 10  && lx < 106) return 0;
    if (lx >= 112 && lx < 208) return 1;
    if (lx >= 214 && lx < 310) return 2;
    return -1;
}

void handleButtonsAndTouch(uint32_t nowMs) {
    static bool wakingInput = false;

    // 1. When screen is off, any button or screen touch wakes the display and swallows that press
    if (g_screenOff) {
        bool anyBtn = M5.BtnA.wasPressed() || M5.BtnB.wasPressed() || M5.BtnC.wasPressed();
        bool anyTouch = M5.Touch.isEnabled() && M5.Touch.getDetail().wasPressed();
        if (anyBtn || anyTouch) {
            wakeScreen(nowMs);
            wakingInput = true;
        }
        return;
    }

    // 2. Ignore the release / hold tail of the press that just woke the screen
    if (wakingInput) {
        bool held = M5.BtnA.isPressed() || M5.BtnB.isPressed() || M5.BtnC.isPressed() ||
                    (M5.Touch.isEnabled() && M5.Touch.getDetail().isPressed());
        if (!held) {
            wakingInput = false;
        }
        return;
    }

    // 3. Reset 10s backlight timer whenever user interacts while awake
    if (M5.BtnA.isPressed() || M5.BtnB.isPressed() || M5.BtnC.isPressed() ||
        (M5.Touch.isEnabled() && M5.Touch.getDetail().isPressed())) {
        g_standbySinceMs = nowMs;
    }

    // 4. Physical buttons / Core2 capacitive bezel buttons (BtnA / BtnB / BtnC)
    static bool btnALongHandled = false;
    if (M5.BtnA.wasPressed()) {
        btnALongHandled = false;
    }
    if (M5.BtnA.isPressed() && !btnALongHandled && M5.BtnA.pressedFor(2000)) {
        btnALongHandled = true;
        actionUnpair();
    }
    if (M5.BtnA.wasReleased() && !btnALongHandled) {
        actionPairOrCancel();
    }
    if (M5.BtnB.wasReleased()) actionNextOrReset();
    if (M5.BtnC.wasReleased()) actionToggleLayout();

    // 5. On-screen button touch (Core2 For AWS, etc.)
    if (!M5.Touch.isEnabled()) return;

    static int      touchBtnDown     = -1;
    static uint32_t touchDownMs      = 0;
    static bool     touchLongHandled = false;

    auto t = M5.Touch.getDetail();
    if (t.wasPressed()) {
        touchBtnDown     = hitOnScreenButton(t.x, t.y);
        touchDownMs      = nowMs;
        touchLongHandled = false;
    }
    if (t.isPressed() && touchBtnDown == 0 && !touchLongHandled && (nowMs - touchDownMs >= 2000)) {
        touchLongHandled = true;
        actionUnpair();
    }
    if (t.wasReleased()) {
        int upBtn = hitOnScreenButton(t.x, t.y);
        if (!touchLongHandled && touchBtnDown >= 0 && upBtn == touchBtnDown) {
            if (upBtn == 0)      actionPairOrCancel();
            else if (upBtn == 1) actionNextOrReset();
            else if (upBtn == 2) actionToggleLayout();
        }
        touchBtnDown = -1;
    }
}

void setup() {
    auto cfg = M5.config();
    M5.begin(cfg);
    g_savedBrightness = M5.Display.getBrightness() ? M5.Display.getBrightness() : 128;

    if (M5.Display.width() < M5.Display.height()) {
        M5.Display.setRotation(M5.Display.getRotation() ^ 1);
    }
    M5.Display.fillScreen(TFT_BLACK);

    g_offsetX = (M5.Display.width()  > UI_W) ? (M5.Display.width()  - UI_W) / 2 : 0;
    g_offsetY = (M5.Display.height() > UI_H) ? (M5.Display.height() - UI_H) / 2 : 0;

    bandCanvas.setColorDepth(16);
    bandCanvas.createSprite(UI_W, BAND_H);

    // Restore saved US/JIS layout preference across reboots
    prefs.begin("typebench", false);
    if (prefs.getUChar("layout", 0) == 1) {
        keyboard.setLayout(BleKbdHost::Layout::JIS);
    }

    keyboard.setPasscodePairing(true);
    keyboard.setKeyReleaseEvents(true);
    keyboard.begin("M5-TypeBench");

    if (!keyboard.hasSavedBond()) {
        keyboard.startPairing(30000);
    }

    resetSession();
    g_lastAnimUs = micros();
}

void loop() {
    M5.update();
    uint32_t nowMs = millis();
    uint32_t nowUs = micros();

    handleButtonsAndTouch(nowMs);

    BleKbdHost::State st;
    if (keyboard.pollStateChange(st)) {
        if (st != BleKbdHost::State::Connected) {
            g_heldKeyCount = 0;
            memset(g_keyDownUs, 0, sizeof(g_keyDownUs));
        }
        if (st == BleKbdHost::State::WaitingReconnect) {
            g_standbySinceMs = nowMs; // Start 10s backlight timer
        } else {
            wakeScreen(nowMs);        // Instant wake on Connecting / Connected / PairingScan / Idle
        }
        g_topDirty    = true;
        g_bottomDirty = true;
    }

    // Turn off backlight if WaitingReconnect persists for 10 seconds
    if (!g_screenOff &&
        keyboard.getState() == BleKbdHost::State::WaitingReconnect &&
        (nowMs - g_standbySinceMs >= STANDBY_BL_TIMEOUT_MS)) {
        sleepScreen();
    }

    if (keyboard.getState() == BleKbdHost::State::PairingScan) {
        uint32_t rem = keyboard.getPairingRemainingSec();
        if (rem != g_lastPairRemSec) {
            g_lastPairRemSec = rem;
            g_topDirty = true;
        }
    }

    uint32_t code = 0;
    bool hasCode = keyboard.getActivePasscode(code);
    if (hasCode != g_hasPasscode || (hasCode && code != g_passcode)) {
        g_hasPasscode = hasCode;
        g_passcode    = code;
        g_laneDirty   = true;
    }

    BleKbdHost::KeyEvent ev;
    while (keyboard.pollEvent(ev)) {
        handleKeyEvent(ev, nowMs, micros());
    }

    if (g_screenOff) {
        delay(20);
        return;
    }

    bool flashing = (nowMs < g_flashErrorUntil);
    if (flashing != g_wasFlashing) {
        g_wasFlashing = flashing;
        g_laneDirty   = true;
    }

    float dt = (nowUs - g_lastAnimUs) / 1000000.0f;
    if (dt >= 0.016f) {
        g_lastAnimUs = nowUs;
        float diff = g_targetScrollPx - g_scrollPx;
        if (std::fabs(diff) > 0.4f) {
            g_scrollPx += diff * std::fmin(1.0f, dt * 18.0f);
            g_laneDirty = true;
        } else if (g_scrollPx != g_targetScrollPx) {
            g_scrollPx  = g_targetScrollPx;
            g_laneDirty = true;
        }

        if (g_laneDirty) {
            drawLane(nowMs);
        }
    }

    static uint32_t lastStatRefreshMs = 0;
    if (g_startMs != 0 && !g_finished && (nowMs - lastStatRefreshMs >= 250)) {
        lastStatRefreshMs = nowMs;
        g_bottomDirty = true;
    }

    if (g_topDirty)    drawTopBar();
    if (g_bottomDirty) drawBottomStats(nowMs);
}
