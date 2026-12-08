#pragma once

#include <stdint.h>
#include <cstddef>

class BleKbdHost {
    public:
    enum class State : uint8_t {
        Idle = 0,          // No saved bonds; scanning stopped
        WaitingReconnect,  // Waiting for a bonded keyboard to power on
        PairingScan,       // Actively scanning for a new keyboard (time-limited)
        Connecting,        // Connecting and performing BLE pairing/encryption
        Connected          // Connected and ready for key input
    };
    
    enum class Error : uint8_t {
        None = 0,
        PairingTimeout,
        ConnectFailed,
        AuthFailed,
        NoHidService,
        SubscribeFailed
    };
    
    enum class SpecialKey : uint8_t {
        None = 0,
        Enter,
        Backspace,
        Tab,
        Escape,
        Delete,
        Right,
        Left,
        Down,
        Up,
        CapsLock,
        NumLock,
        HankakuZenkaku,
        Muhenkan,
        Henkan,
        KatakanaHiragana,
        Kana,
        Eisu,
        F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
        PrintScreen,
        ScrollLock,
        Pause,
        Insert,
        Home,
        PageUp,
        End,
        PageDown,
        // Consumer Control (Media / System keys, Usage Page 0x0C)
        Power,
        BrightnessUp,
        BrightnessDown,
        MediaNext,
        MediaPrev,
        MediaStop,
        MediaPlayPause,
        VolumeMute,
        VolumeUp,
        VolumeDown,
        Calculator,
        AcSearch,
        AcHome,
        AcBack,
        AcForward,
        AcShowAllWindows
    };
    
    enum class Layout : uint8_t {
        US = 0,
        JIS
    };
    
    struct KeyEvent {
        char ascii;            // Decoded ASCII on key-down (always 0 on key-up or non-printable/media keys)
        uint8_t keycode;       // Raw HID Usage ID (Page 0x07; 0 for consumer events)
        uint8_t modifier;      // Raw HID modifier bitmask
        SpecialKey special;    // Decoded special or media key enum (SpecialKey::None if unmapped)
        uint16_t consumerCode; // Non-zero when triggered by a Consumer Control (media) key
        bool pressed;          // True for key-down / press, false for key-up / release
        
        bool shiftPressed() const { return (modifier & 0x22) != 0; }
        bool ctrlPressed()  const { return (modifier & 0x11) != 0; }
        bool altPressed()   const { return (modifier & 0x44) != 0; }
        bool guiPressed()   const { return (modifier & 0x88) != 0; }
        bool isConsumer()   const { return consumerCode != 0; }
    };

    struct PairedDevice {
        char address[18]; // e.g., "aa:bb:cc:dd:ee:ff"
        char name[32];    // Saved device name (empty string if unknown)
        bool connected;   // True if currently connected
    };
    
    BleKbdHost();
    ~BleKbdHost();
    
    // Prevent instance copying
    BleKbdHost(const BleKbdHost&) = delete;
    BleKbdHost& operator=(const BleKbdHost&) = delete;
    
    // Initialize BLE host (enters WaitingReconnect if bonds exist, otherwise Idle)
    void begin(const char* hostName = "ESP32-BleHost", bool initBleStack = true);
    
    // --- Pairing & Connection Control (Non-blocking) ---
    void setPasscodePairing(bool enable);          // Enable 6-digit Passcode display (call before begin())
    bool getPasscodePairing() const;               // True if Passcode display mode is enabled
    void startPairing(uint32_t timeoutMs = 30000); // Start scanning for a new keyboard
    void cancelPairing();                          // Cancel active pairing scan or passcode wait
    void requestUnpair();                          // Delete managed keyboard bonds and return to Idle
    bool hasSavedBond() const;                     // Check if at least one bond is saved
    int getPairedCount() const;                    // Get number of saved bonds
    bool getPairedDevice(int index, PairedDevice& outDevice) const; // Get saved device info by index

    // --- Status Queries (For UI) ---
    State getState() const;
    bool pollStateChange(State& outState);
    bool isConnected() const;
    uint32_t getPairingRemainingSec() const;       // Remaining seconds during PairingScan
    const char* getDeviceName() const;
    Error getLastError() const;
    bool pollPasscode(uint32_t& outPasscode);            // True once when a 6-digit passcode must be typed
    bool getActivePasscode(uint32_t& outPasscode) const; // True while waiting for passcode entry on keyboard
    
    // --- Key Input & LED Output ---
    bool pollEvent(KeyEvent& outEvent);
    char readChar();
    void setKeyReleaseEvents(bool enable);
    bool getKeyReleaseEvents() const;
    bool sendLedReport(uint8_t ledMask);
    
    // --- Keyboard Layout & Keypad Mode ---
    void setLayout(Layout layout);
    Layout getLayout() const;
    void setNumLock(bool enable);
    bool getNumLock() const;
    
    // --- Diagnostic & Raw HID Report Callbacks ---
    using RawReportCallback = void (*)(uint16_t handle, const uint8_t* data, size_t len);
    void setRawReportCallback(RawReportCallback cb);

    using DebugLogCallback = void (*)(const char* message);
    void setDebugLogCallback(DebugLogCallback cb);

    private:
    struct Impl;
    Impl* impl_;
};
