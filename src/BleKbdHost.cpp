#include "BleKbdHost.h"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <atomic>
#include <cstring>

#ifdef BLE_KBD_HOST_DEBUG
#define BLE_KBD_LOG(...) Serial.printf(__VA_ARGS__)
#else
#define BLE_KBD_LOG(...) do {} while (0)
#endif

namespace {
    const NimBLEUUID UUID_GAP_SERVICE((uint16_t)0x1800);
    const NimBLEUUID UUID_DEVICE_NAME((uint16_t)0x2A00);
    const NimBLEUUID UUID_HID_SERVICE((uint16_t)0x1812);
    const NimBLEUUID UUID_REPORT_MAP((uint16_t)0x2A4B);
    const NimBLEUUID UUID_BOOT_KB_INPUT((uint16_t)0x2A22);
    const NimBLEUUID UUID_BOOT_KB_OUTPUT((uint16_t)0x2A32);
    const NimBLEUUID UUID_HID_REPORT((uint16_t)0x2A4D);
    const NimBLEUUID UUID_PROTOCOL_MODE((uint16_t)0x2A4E);

    const char* NVS_NAMESPACE = "blekbdhost";
    
    const char KEYMAP_NORMAL[] = {
        0, 0, 0, 0,
        'a','b','c','d','e','f','g','h','i','j','k','l','m',
        'n','o','p','q','r','s','t','u','v','w','x','y','z',
        '1','2','3','4','5','6','7','8','9','0',
        '\n', 0x1B, '\b', '\t', ' ', '-', '=', '[', ']', '\\',
        '#', ';', '\'', '`', ',', '.', '/'
    };
    
    const char KEYMAP_SHIFT[] = {
        0, 0, 0, 0,
        'A','B','C','D','E','F','G','H','I','J','K','L','M',
        'N','O','P','Q','R','S','T','U','V','W','X','Y','Z',
        '!','@','#','$','%','^','&','*','(',')',
        '\n', 0x1B, '\b', '\t', ' ', '_', '+', '{', '}', '|',
        '~', ':', '"', '~', '<', '>', '?'
    };
    
    // JIS layout HID Usage ID (0x04 - 0x38) -> ASCII lookup tables
    const char JIS_KEYMAP_NORMAL[] = {
        0, 0, 0, 0,
        'a','b','c','d','e','f','g','h','i','j','k','l','m',
        'n','o','p','q','r','s','t','u','v','w','x','y','z',
        '1','2','3','4','5','6','7','8','9','0',
        '\n', 0x1B, '\b', '\t', ' ', '-', '^', '@', '[', ']',
        ']', ';', ':', 0, ',', '.', '/'
    };
    
    const char JIS_KEYMAP_SHIFT[] = {
        0, 0, 0, 0,
        'A','B','C','D','E','F','G','H','I','J','K','L','M',
        'N','O','P','Q','R','S','T','U','V','W','X','Y','Z',
        '!','"','#','$','%','&','\'','(',')', 0,
        '\n', 0x1B, '\b', '\t', ' ', '=', '~', '`', '{', '}',
        '}', '+', '*', 0, '<', '>', '?'
    };
    
    // Normalize resolved address types (2: PUBLIC_ID, 3: RANDOM_ID) to base types (0: PUBLIC, 1: RANDOM)
    NimBLEAddress toBaseAddress(const NimBLEAddress& addr) {
        return NimBLEAddress(addr.toString(), addr.getType() & 0x01);
    }
    
    // Check if peer is bonded even if its address type changed after RPA resolution
    bool isPeerBonded(const NimBLEAddress& addr) {
        if (NimBLEDevice::isBonded(addr)) return true;
        NimBLEAddress baseAddr = toBaseAddress(addr);
        if (NimBLEDevice::isBonded(baseAddr)) return true;
        
        int count = NimBLEDevice::getNumBonds();
        std::string targetStr = addr.toString();
        for (int i = 0; i < count; i++) {
            if (NimBLEDevice::getBondedAddress(i).toString() == targetStr) {
                return true;
            }
        }
        return false;
    }

    // Strip colons to fit within NVS 15-char key limit (12 chars)
    void makeNvsKey(const NimBLEAddress& addr, char outKey[13]) {
        std::string s = addr.toString();
        int j = 0;
        for (char c : s) {
            if (c != ':' && j < 12) {
                outKey[j++] = c;
            }
        }
        outKey[j] = '\0';
    }

    void savePeerNameToNvs(const NimBLEAddress& addr, const char* name) {
        if (!name || name[0] == '\0' || addr.toString() == name) return;
        char key[13];
        makeNvsKey(addr, key);
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) {
            prefs.putString(key, name);
            prefs.end();
        }
    }

    void loadPeerNameFromNvs(const NimBLEAddress& addr, char* outName, size_t maxLen) {
        if (!outName || maxLen == 0) return;
        outName[0] = '\0';
        char key[13];
        makeNvsKey(addr, key);
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, true)) {
            if (prefs.isKey(key)) {
                String val = prefs.getString(key, "");
                strncpy(outName, val.c_str(), maxLen - 1);
                outName[maxLen - 1] = '\0';
            }
            prefs.end();
        }
    }

    void removePeerNameFromNvs(const NimBLEAddress& addr) {
        char key[13];
        makeNvsKey(addr, key);
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) {
            if (prefs.isKey(key)) {
                prefs.remove(key);
            }
            prefs.end();
        }
    }

    void clearAllPeerNamesInNvs() {
        Preferences prefs;
        if (prefs.begin(NVS_NAMESPACE, false)) {
            prefs.clear();
            prefs.end();
        }
    }
} // namespace

struct BleKbdHost::Impl : public NimBLEScanCallbacks, public NimBLEClientCallbacks {
    QueueHandle_t eventQueue = nullptr;
    SemaphoreHandle_t wakeSem = nullptr;
    TaskHandle_t taskHandle = nullptr;
    NimBLEClient* pClient = nullptr;
    NimBLERemoteCharacteristic* pLedOutChar = nullptr;
    
    NimBLEAddress targetAddress{};
    char candidateName[32] = {0};
    std::atomic<bool> hasTarget{false};
    
    std::atomic<State> state{State::Idle};
    std::atomic<bool> stateChanged{true};
    std::atomic<Error> lastError{Error::None};
    std::atomic<uint32_t> pairingReqTimeoutMs{30000};
    std::atomic<TickType_t> pairingDeadlineTick{0};
    
    std::atomic<bool> pairRequested{false};
    std::atomic<bool> cancelPairRequested{false};
    std::atomic<bool> unpairRequested{false};
    std::atomic<bool> disconnectedFlag{false};
    std::atomic<Layout> layout{Layout::US};
    std::atomic<bool> emitRelease{false};
    std::atomic<RawReportCallback> rawCallback{nullptr};
    
    bool started = false;
    bool pairingMode = false;
    char peerName[32] = {0};
    char connectedAddrStr[18] = {0};
    uint8_t prevKeys[10] = {0}; // Supports up to 10 simultaneous keys
    uint16_t prevConsumer = 0;  // Tracks active 16-bit Consumer Control usage
    
    Impl() {
        eventQueue = xQueueCreate(32, sizeof(KeyEvent));
        wakeSem = xSemaphoreCreateBinary();
    }
    
    ~Impl() {
        if (taskHandle) vTaskDelete(taskHandle);
        if (wakeSem) vSemaphoreDelete(wakeSem);
        if (eventQueue) vQueueDelete(eventQueue);
    }
    
    void notifyWorker() {
        if (wakeSem) xSemaphoreGive(wakeSem);
    }
    
    void setState(State next) {
        State prev = state.exchange(next, std::memory_order_acq_rel);
        if (prev != next) {
            stateChanged.store(true, std::memory_order_release);
        }
    }
    
    void checkAdvertisedDevice(const NimBLEAdvertisedDevice* advertisedDevice, bool isCompleteResult) {
        if (hasTarget.load(std::memory_order_acquire)) return;
        
        State cur = state.load(std::memory_order_acquire);
        bool match = false;
        
        if (cur == State::WaitingReconnect) {
            // Match bonded keyboards immediately even on initial packets (e.g., Directed Adv)
            match = isPeerBonded(advertisedDevice->getAddress());
        } else if (cur == State::PairingScan && isCompleteResult) {
            // During new pairing, wait for complete Scan Response (onResult) to check HID UUID
            match = advertisedDevice->isAdvertisingService(UUID_HID_SERVICE);
        }
        
        if (match) {
            targetAddress = advertisedDevice->getAddress();
            std::string name = advertisedDevice->getName();
            strncpy(candidateName, name.c_str(), sizeof(candidateName) - 1);
            candidateName[sizeof(candidateName) - 1] = '\0';
            
            hasTarget.store(true, std::memory_order_release);
            NimBLEDevice::getScan()->stop();
            notifyWorker();
        }
    }
    
    void onDiscovered(const NimBLEAdvertisedDevice* advertisedDevice) override {
        checkAdvertisedDevice(advertisedDevice, false);
    }
    
    void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {
        checkAdvertisedDevice(advertisedDevice, true);
    }
    
    void onDisconnect(NimBLEClient* client, int reason) override {
        if (emitRelease.load(std::memory_order_acquire) && eventQueue) {
            for (size_t j = 0; j < sizeof(prevKeys); j++) {
                if (prevKeys[j] >= 0x04) {
                    KeyEvent rel = makeKeyRelease(0, prevKeys[j]);
                    xQueueSend(eventQueue, &rel, 0);
                }
            }
            if (prevConsumer != 0) {
                KeyEvent rel = makeConsumerRelease(prevConsumer);
                xQueueSend(eventQueue, &rel, 0);
            }
        }
        pLedOutChar = nullptr;
        connectedAddrStr[0] = '\0';
        memset(prevKeys, 0, sizeof(prevKeys));
        prevConsumer = 0;
        disconnectedFlag.store(true, std::memory_order_release);
        notifyWorker();
    }
    
    void stopScan() {
        hasTarget.store(false, std::memory_order_release);
        NimBLEScan* pScan = NimBLEDevice::getScan();
        if (pScan->isScanning()) {
            pScan->stop();
        }
    }
    
    // Transition to WaitingReconnect or Idle depending on saved bonds
    void enterDefaultStandby() {
        // Use low-duty passive scan during WaitingReconnect to minimize power consumption and heat
        pairingMode = false;
        hasTarget.store(false, std::memory_order_release);
        NimBLEScan* pScan = NimBLEDevice::getScan();
        
        if (NimBLEDevice::getNumBonds() > 0) {
            setState(State::WaitingReconnect);
            if (pScan->isScanning()) pScan->stop();
            pScan->clearResults();
            pScan->setActiveScan(false); // Passive scan (no SCAN_REQ transmissions)
            pScan->setInterval(150);     // 150 ms scan interval
            pScan->setWindow(30);        // 30 ms scan window (20% duty cycle)
            pScan->start(0, false, true);
        } else {
            if (pScan->isScanning()) pScan->stop();
            setState(State::Idle);
        }
    }
    
    void enterPairingScan(uint32_t timeoutMs) {
        // Use high-duty active scan during the time-limited PairingScan window
        // to reliably capture HID Service UUID (0x1812) in Scan Responses
        if (pClient && pClient->isConnected()) {
            pClient->disconnect();
        }
        stopScan();
        
        pairingMode = true;
        lastError.store(Error::None, std::memory_order_release);
        TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeoutMs);
        pairingDeadlineTick.store(deadline, std::memory_order_release);
        
        setState(State::PairingScan);
        NimBLEScan* pScan = NimBLEDevice::getScan();
        pScan->clearResults();
        pScan->setActiveScan(true); // Active scan required to retrieve HID UUID
        pScan->setInterval(100);    // 100 ms scan interval
        pScan->setWindow(80);       // 80 ms scan window (80% duty cycle)
        pScan->start(0, false, true);
    }
    
    bool connectToTarget(const NimBLEAddress& addr, bool fromPairingScan) {
        setState(State::Connecting);
        
        if (fromPairingScan && isPeerBonded(addr)) {
            NimBLEDevice::deleteBond(addr);
            NimBLEDevice::deleteBond(toBaseAddress(addr));
            removePeerNameFromNvs(addr);
        }
        
        if (!pClient) {
            pClient = NimBLEDevice::createClient();
            pClient->setClientCallbacks(this, false);
            pClient->setConnectTimeout(6000);
        }
        
        bool connected = pClient->connect(addr);
        if (!connected && addr.getType() >= 2) {
            connected = pClient->connect(toBaseAddress(addr));
        }
        if (!connected) {
            BLE_KBD_LOG("[BleKbdHost] connect() failed\n");
            lastError.store(Error::ConnectFailed, std::memory_order_release);
            return false;
        }
        
        // Verify HID service (0x1812) exists before initiating pairing/encryption
        NimBLERemoteService* pHidSvc = pClient->getService(UUID_HID_SERVICE);
        if (!pHidSvc) {
            lastError.store(Error::NoHidService, std::memory_order_release);
            pClient->disconnect();
            return false;
        }
        
        // Encrypt and bond after confirming it is an HID device
        if (!pClient->secureConnection()) {
            BLE_KBD_LOG("[BleKbdHost] secureConnection() failed\n");
            lastError.store(Error::AuthFailed, std::memory_order_release);
            pClient->disconnect();
            return false;
        }
        
        // Resolve device name (Advertised -> GAP 0x2A00 -> NVS history -> MAC address)
        if (candidateName[0] != '\0') {
            strncpy(peerName, candidateName, sizeof(peerName) - 1);
            peerName[sizeof(peerName) - 1] = '\0';
        } else {
            NimBLERemoteService* pGap = pClient->getService(UUID_GAP_SERVICE);
            NimBLERemoteCharacteristic* pNameChr = pGap ? pGap->getCharacteristic(UUID_DEVICE_NAME) : nullptr;
            std::string gapName = (pNameChr && pNameChr->canRead()) ? pNameChr->readValue() : "";
            if (!gapName.empty()) {
                strncpy(peerName, gapName.c_str(), sizeof(peerName) - 1);
                peerName[sizeof(peerName) - 1] = '\0';
            } else {
                loadPeerNameFromNvs(addr, peerName, sizeof(peerName));
                if (peerName[0] == '\0') {
                    std::string mac = addr.toString();
                    strncpy(peerName, mac.c_str(), sizeof(peerName) - 1);
                    peerName[sizeof(peerName) - 1] = '\0';
                }
            }
        }
        
        auto notifyCb = [this](NimBLERemoteCharacteristic* pChr, uint8_t* pData, size_t len, bool isNotify) {
            this->handleNotify(pChr->getHandle(), pData, len);
        };

        int subscribedCount = 0;
        pLedOutChar = nullptr;
        
        // Reset report state and event queue before enabling notifications
        memset(prevKeys, 0, sizeof(prevKeys));
        prevConsumer = 0;
        xQueueReset(eventQueue);

        // 1. Read Report Map (0x2A4B) once like macOS/Windows (required by many keyboards)
        NimBLERemoteCharacteristic* pMap = pHidSvc->getCharacteristic(UUID_REPORT_MAP);
        if (pMap && pMap->canRead()) {
            pMap->readValue();
        }
        
        // 2. Set Protocol Mode to Report Mode (0x01)
        NimBLERemoteCharacteristic* pProto = pHidSvc->getCharacteristic(UUID_PROTOCOL_MODE);
        if (pProto && (pProto->canWriteNoResponse() || pProto->canWrite())) {
            uint8_t reportMode = 0x01;
            pProto->writeValue(&reportMode, 1, !pProto->canWriteNoResponse());
        }
        
        // 3. Subscribe to all Notify-capable Input Reports (0x2A4D)
        const auto& chars = pHidSvc->getCharacteristics(true);
        for (auto* pChr : chars) {
            if (pChr->getUUID().equals(UUID_HID_REPORT) && pChr->canNotify()) {
                if (pChr->subscribe(true, notifyCb)) {
                    subscribedCount++;
                }
            }
        }
        
        // 4. Fallback to Boot Keyboard Input (0x2A22) only if no 0x2A4D found
        if (subscribedCount == 0) {
            NimBLERemoteCharacteristic* pBootIn = pHidSvc->getCharacteristic(UUID_BOOT_KB_INPUT);
            if (pBootIn && pBootIn->canNotify()) {
                if (pBootIn->subscribe(true, notifyCb)) {
                    subscribedCount++;
                }
            }
        }
        
        NimBLERemoteCharacteristic* pBootOut = pHidSvc->getCharacteristic(UUID_BOOT_KB_OUTPUT);
        if (pBootOut && (pBootOut->canWrite() || pBootOut->canWriteNoResponse())) {
            pLedOutChar = pBootOut;
        }
        
        // 5. Disconnect and fail if no characteristics were subscribed
        if (subscribedCount == 0) {
            NimBLEAddress peerAddr = pClient->getPeerAddress();
            lastError.store(Error::SubscribeFailed, std::memory_order_release);
            pClient->disconnect();
            if (fromPairingScan) {
                NimBLEDevice::deleteBond(peerAddr);
                NimBLEDevice::deleteBond(toBaseAddress(peerAddr));
                NimBLEDevice::deleteBond(addr);
                NimBLEDevice::deleteBond(toBaseAddress(addr));
            }
            return false;
        }        
         
        savePeerNameToNvs(addr, peerName);
        std::string addrStr = addr.toString();
        strncpy(connectedAddrStr, addrStr.c_str(), sizeof(connectedAddrStr) - 1);
        connectedAddrStr[sizeof(connectedAddrStr) - 1] = '\0';

        BLE_KBD_LOG("[BleKbdHost] Connected (%s), subscribed=%d\n", peerName, subscribedCount);
        lastError.store(Error::None, std::memory_order_release);
        pairingMode = false;
        setState(State::Connected);
        return true;
    }
    
    void handleNotify(uint16_t handle, uint8_t* pData, size_t length) {
        auto cb = rawCallback.load(std::memory_order_acquire);
        if (cb) {
            cb(handle, pData, length);
        }

        if (!eventQueue || !pData) return;
        const bool wantRelease = emitRelease.load(std::memory_order_acquire);

        // 2-byte Consumer Control report (Usage Page 0x0C, little-endian 16-bit Usage ID)
        if (length == 2) {
            uint16_t usage = static_cast<uint16_t>(pData[0]) | (static_cast<uint16_t>(pData[1]) << 8);
            if (usage != prevConsumer) {
                if (wantRelease && prevConsumer != 0) {
                    KeyEvent rel = makeConsumerRelease(prevConsumer);
                    xQueueSend(eventQueue, &rel, 0);
                }
                if (usage != 0) {
                    KeyEvent ev = decodeConsumer(usage);
                    xQueueSend(eventQueue, &ev, 0);
                }
                prevConsumer = usage;
            }
            return;
        }

        if (length < 8) return;
        
        uint8_t modifier = pData[0];
        size_t keyOffset = 2; // Standard 8-byte format: [Mod, Reserved, Key1..Key6]
        size_t keyCount  = 6;
        
        if (length == 11) {
            // 11-byte format (e.g., Buffalo): [Mod, Key1..Key10]
            keyOffset = 1;
            keyCount  = 10;
        }
        
        if (keyOffset + keyCount > length) {
            keyCount = length - keyOffset;
        }
        if (keyCount > sizeof(prevKeys)) {
            keyCount = sizeof(prevKeys);
        }

        // Ignore HID ErrorRollOver / error codes (0x01..0x03) so held keys are not falsely released
        for (size_t i = 0; i < keyCount; i++) {
            uint8_t k = pData[keyOffset + i];
            if (k >= 0x01 && k <= 0x03) return;
        }

        // 1. Emit key-up events for keys no longer present in the current report
        if (wantRelease) {
            for (size_t j = 0; j < sizeof(prevKeys); j++) {
                uint8_t oldKey = prevKeys[j];
                if (oldKey < 0x04) continue;

                bool stillPressed = false;
                for (size_t i = 0; i < keyCount; i++) {
                    if (pData[keyOffset + i] == oldKey) {
                        stillPressed = true;
                        break;
                    }
                }
                if (!stillPressed) {
                    KeyEvent rel = makeKeyRelease(modifier, oldKey);
                    xQueueSend(eventQueue, &rel, 0);
                }
            }
        }
        
        // 2. Emit key-down events for newly added keys
        for (size_t i = 0; i < keyCount; i++) {
            uint8_t key = pData[keyOffset + i];
            if (key < 0x04) continue;
            
            bool alreadyPressed = false;
            for (size_t j = 0; j < sizeof(prevKeys); j++) {
                if (prevKeys[j] == key) {
                    alreadyPressed = true;
                    break;
                }
            }
            if (!alreadyPressed) {
                KeyEvent ev = decodeKey(modifier, key);
                xQueueSend(eventQueue, &ev, 0);
            }
        }
        
        memset(prevKeys, 0, sizeof(prevKeys));
        memcpy(prevKeys, &pData[keyOffset], keyCount);
    }
    
    KeyEvent decodeConsumer(uint16_t usage) const {
        KeyEvent ev{0, 0, 0, SpecialKey::None, usage, true};
        switch (usage) {
            case 0x0030: ev.special = SpecialKey::Power;          break;
            case 0x006F: ev.special = SpecialKey::BrightnessUp;   break;
            case 0x0070: ev.special = SpecialKey::BrightnessDown; break;
            case 0x00B5: ev.special = SpecialKey::MediaNext;      break;
            case 0x00B6: ev.special = SpecialKey::MediaPrev;      break;
            case 0x00B7: ev.special = SpecialKey::MediaStop;      break;
            case 0x00CD: ev.special = SpecialKey::MediaPlayPause; break;
            case 0x00E2: ev.special = SpecialKey::VolumeMute;     break;
            case 0x00E9: ev.special = SpecialKey::VolumeUp;       break;
            case 0x00EA: ev.special = SpecialKey::VolumeDown;     break;
            case 0x0221: ev.special = SpecialKey::AcSearch;       break;
            case 0x0223: ev.special = SpecialKey::AcHome;         break;
            case 0x0224: ev.special = SpecialKey::AcBack;         break;
            case 0x0225: ev.special = SpecialKey::AcForward;      break;
        }
        return ev;
    }

    KeyEvent makeConsumerRelease(uint16_t usage) const {
        KeyEvent ev = decodeConsumer(usage);
        ev.pressed = false;
        ev.ascii = 0;
        return ev;
    }

    KeyEvent decodeKey(uint8_t modifier, uint8_t keycode) const {
        KeyEvent ev{0, keycode, modifier, SpecialKey::None, 0, true};
        switch (keycode) {
            case 0x28: ev.special = SpecialKey::Enter;       ev.ascii = '\n'; return ev;
            case 0x29: ev.special = SpecialKey::Escape;         return ev;
            case 0x2A: ev.special = SpecialKey::Backspace;   ev.ascii = '\b'; return ev;
            case 0x2B: ev.special = SpecialKey::Tab;         ev.ascii = '\t'; return ev;
            case 0x39: ev.special = SpecialKey::CapsLock;           return ev;
            case 0x3A: ev.special = SpecialKey::F1;                 return ev;
            case 0x3B: ev.special = SpecialKey::F2;                 return ev;
            case 0x3C: ev.special = SpecialKey::F3;                 return ev;
            case 0x3D: ev.special = SpecialKey::F4;                 return ev;
            case 0x3E: ev.special = SpecialKey::F5;                 return ev;
            case 0x3F: ev.special = SpecialKey::F6;                 return ev;
            case 0x40: ev.special = SpecialKey::F7;                 return ev;
            case 0x41: ev.special = SpecialKey::F8;                 return ev;
            case 0x42: ev.special = SpecialKey::F9;                 return ev;
            case 0x43: ev.special = SpecialKey::F10;                return ev;
            case 0x44: ev.special = SpecialKey::F11;                return ev;
            case 0x45: ev.special = SpecialKey::F12;                return ev;
            case 0x46: ev.special = SpecialKey::PrintScreen;        return ev;
            case 0x47: ev.special = SpecialKey::ScrollLock;         return ev;
            case 0x48: ev.special = SpecialKey::Pause;              return ev;
            case 0x49: ev.special = SpecialKey::Insert;             return ev;
            case 0x4A: ev.special = SpecialKey::Home;               return ev;
            case 0x4B: ev.special = SpecialKey::PageUp;             return ev;
            case 0x4C: ev.special = SpecialKey::Delete;             return ev;
            case 0x4D: ev.special = SpecialKey::End;                return ev;
            case 0x4E: ev.special = SpecialKey::PageDown;           return ev;
            case 0x4F: ev.special = SpecialKey::Right;              return ev;
            case 0x50: ev.special = SpecialKey::Left;               return ev;
            case 0x51: ev.special = SpecialKey::Down;               return ev;
            case 0x52: ev.special = SpecialKey::Up;                 return ev;
            case 0x88: ev.special = SpecialKey::KatakanaHiragana;   return ev;
            case 0x8A: ev.special = SpecialKey::Henkan;             return ev;
            case 0x8B: ev.special = SpecialKey::Muhenkan;           return ev;
            case 0x90: ev.special = SpecialKey::Kana;               return ev;
            case 0x91: ev.special = SpecialKey::Eisu;               return ev;
        }
        
        bool shift = (modifier & 0x22) != 0;
        Layout curLayout = layout.load(std::memory_order_acquire);
        
        if (curLayout == Layout::JIS) {
            if (keycode == 0x35) {
                ev.special = SpecialKey::HankakuZenkaku;
                return ev;
            }
            // JIS-specific keys: International1 (0x87 = Ro), International3 (0x89 = Yen)
            if (keycode == 0x87) {
                ev.ascii = shift ? '_' : '\\';
                return ev;
            }
            if (keycode == 0x89) {
                ev.ascii = shift ? '|' : '\\';
                return ev;
            }
            if (keycode < sizeof(JIS_KEYMAP_NORMAL)) {
                ev.ascii = shift ? JIS_KEYMAP_SHIFT[keycode] : JIS_KEYMAP_NORMAL[keycode];
            }
            return ev;
        }
        
        if (keycode < sizeof(KEYMAP_NORMAL)) {
            ev.ascii = shift ? KEYMAP_SHIFT[keycode] : KEYMAP_NORMAL[keycode];
        }
        return ev;
    }

    KeyEvent makeKeyRelease(uint8_t modifier, uint8_t keycode) const {
        KeyEvent ev = decodeKey(modifier, keycode);
        ev.pressed = false;
        ev.ascii = 0;
        return ev;
    }
    
    static void workerTask(void* arg) {
        auto* self = static_cast<Impl*>(arg);
        self->enterDefaultStandby();
        
        while (true) {
            xSemaphoreTake(self->wakeSem, pdMS_TO_TICKS(500));
            
            // 1. Handle unpair all request
            if (self->unpairRequested.exchange(false, std::memory_order_acq_rel)) {
                self->stopScan();
                if (self->pClient && self->pClient->isConnected()) {
                    self->pClient->disconnect();
                }
                self->disconnectedFlag.store(false, std::memory_order_release);
                NimBLEDevice::deleteAllBonds();
                clearAllPeerNamesInNvs();
                self->peerName[0] = '\0';
                self->connectedAddrStr[0] = '\0';
                self->lastError.store(Error::None, std::memory_order_release);
                vTaskDelay(pdMS_TO_TICKS(200));
                self->enterDefaultStandby();
                self->stateChanged.store(true, std::memory_order_release);
                continue;
            }
            
            // 2. Handle pairing cancel request
            if (self->cancelPairRequested.exchange(false, std::memory_order_acq_rel)) {
                self->stopScan();
                self->enterDefaultStandby();
                continue;
            }
            
            // 3. Handle new pairing start request
            if (self->pairRequested.exchange(false, std::memory_order_acq_rel)) {
                uint32_t ms = self->pairingReqTimeoutMs.load(std::memory_order_acquire);
                self->enterPairingScan(ms);
                continue;
            }
            
            // 4. Handle disconnection event
            if (self->disconnectedFlag.exchange(false, std::memory_order_acq_rel)) {
                if (self->state.load(std::memory_order_acquire) != State::PairingScan) {
                    self->enterDefaultStandby();
                }
                continue;
            }
            
            // 5. Connect to discovered target device
            if (self->state.load(std::memory_order_acquire) != State::Connected &&
                self->hasTarget.exchange(false, std::memory_order_acq_rel)) {
                
                NimBLEAddress addr = self->targetAddress;
                bool wasPairing = self->pairingMode;
                
                if (!self->connectToTarget(addr, wasPairing)) {
                    self->disconnectedFlag.store(false, std::memory_order_release);
                    
                    // Resume pairing scan if time remains; otherwise return to default standby
                    TickType_t deadline = self->pairingDeadlineTick.load(std::memory_order_acquire);
                    if (wasPairing && (int32_t)(deadline - xTaskGetTickCount()) > 0) {
                        self->setState(State::PairingScan);
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        NimBLEScan* pScan = NimBLEDevice::getScan();
                        pScan->clearResults();
                        pScan->start(0, false, true);
                    } else {
                        self->setState(NimBLEDevice::getNumBonds() > 0 ? State::WaitingReconnect : State::Idle);
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        self->enterDefaultStandby();
                    }
                }
                continue;
            }
            
            // 6. Monitor pairing scan timeout
            if (self->state.load(std::memory_order_acquire) == State::PairingScan) {
                TickType_t deadline = self->pairingDeadlineTick.load(std::memory_order_acquire);
                if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) {
                    self->stopScan();
                    self->lastError.store(Error::PairingTimeout, std::memory_order_release);
                    self->enterDefaultStandby();
                }
            }
        }
    }
};

// --- Public API Wrapper ---

BleKbdHost::BleKbdHost() : impl_(new Impl()) {}
BleKbdHost::~BleKbdHost() { delete impl_; }

void BleKbdHost::begin(const char* hostName, bool initBleStack) {
    if (impl_->started) return;
    impl_->started = true;
    
    if (initBleStack) {
        NimBLEDevice::init(hostName);
        NimBLEDevice::setSecurityAuth(true, false, true);
        NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
        NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
        NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    }
    
    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setScanCallbacks(impl_, false);
    
    xTaskCreate(Impl::workerTask, "BleKbTask", 6144, impl_, 1, &impl_->taskHandle);
}

void BleKbdHost::startPairing(uint32_t timeoutMs) {
    impl_->pairingReqTimeoutMs.store(timeoutMs, std::memory_order_release);
    impl_->pairRequested.store(true, std::memory_order_release);
    impl_->notifyWorker();
}

void BleKbdHost::cancelPairing() {
    impl_->cancelPairRequested.store(true, std::memory_order_release);
    impl_->notifyWorker();
}

void BleKbdHost::requestUnpair() {
    impl_->unpairRequested.store(true, std::memory_order_release);
    impl_->notifyWorker();
}

bool BleKbdHost::hasSavedBond() const {
    return impl_->started && NimBLEDevice::getNumBonds() > 0;
}

int BleKbdHost::getPairedCount() const {
    if (!impl_->started) return 0;
    return NimBLEDevice::getNumBonds();
}

bool BleKbdHost::getPairedDevice(int index, PairedDevice& outDevice) const {
    memset(&outDevice, 0, sizeof(outDevice));
    if (!impl_->started) return false;

    int count = NimBLEDevice::getNumBonds();
    if (index < 0 || index >= count) return false;

    NimBLEAddress bondAddr = NimBLEDevice::getBondedAddress(index);
    std::string addrStr = bondAddr.toString();
    strncpy(outDevice.address, addrStr.c_str(), sizeof(outDevice.address) - 1);

    loadPeerNameFromNvs(bondAddr, outDevice.name, sizeof(outDevice.name));
    outDevice.connected = isConnected() && (strcmp(impl_->connectedAddrStr, outDevice.address) == 0);
    return true;
}

BleKbdHost::State BleKbdHost::getState() const {
    return impl_->state.load(std::memory_order_acquire);
}

bool BleKbdHost::pollStateChange(State& outState) {
    if (impl_->stateChanged.exchange(false, std::memory_order_acq_rel)) {
        outState = impl_->state.load(std::memory_order_acquire);
        return true;
    }
    return false;
}

bool BleKbdHost::isConnected() const {
    return getState() == State::Connected;
}

uint32_t BleKbdHost::getPairingRemainingSec() const {
    if (getState() != State::PairingScan) return 0;
    TickType_t deadline = impl_->pairingDeadlineTick.load(std::memory_order_acquire);
    int32_t diffTicks = (int32_t)(deadline - xTaskGetTickCount());
    if (diffTicks <= 0) return 0;
    return (uint32_t)((diffTicks * portTICK_PERIOD_MS + 999) / 1000);
}

const char* BleKbdHost::getDeviceName() const {
    return isConnected() ? impl_->peerName : "";
}

BleKbdHost::Error BleKbdHost::getLastError() const {
    return impl_->lastError.load(std::memory_order_acquire);
}

bool BleKbdHost::pollEvent(KeyEvent& outEvent) {
    return xQueueReceive(impl_->eventQueue, &outEvent, 0) == pdTRUE;
}

char BleKbdHost::readChar() {
    KeyEvent ev;
    while (pollEvent(ev)) {
        if (ev.pressed && ev.ascii != 0) return ev.ascii;
    }
    return 0;
}

void BleKbdHost::setKeyReleaseEvents(bool enable) {
    impl_->emitRelease.store(enable, std::memory_order_release);
}

bool BleKbdHost::getKeyReleaseEvents() const {
    return impl_->emitRelease.load(std::memory_order_acquire);
}

bool BleKbdHost::sendLedReport(uint8_t ledMask) {
    if (!isConnected() || !impl_->pLedOutChar) return false;
    bool needResp = impl_->pLedOutChar->canWrite();
    return impl_->pLedOutChar->writeValue(&ledMask, 1, needResp);
}

void BleKbdHost::setLayout(Layout layout) {
    impl_->layout.store(layout, std::memory_order_release);
}

BleKbdHost::Layout BleKbdHost::getLayout() const {
    return impl_->layout.load(std::memory_order_acquire);
}

void BleKbdHost::setRawReportCallback(RawReportCallback cb) {
    impl_->rawCallback.store(cb, std::memory_order_release);
}