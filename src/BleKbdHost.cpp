#include "BleKbdHost.h"
#include "internal/BleKbdHid.h"
#include "internal/BleKbdLabels.h"
#if defined(ARDUINO) && defined(BLE_KBD_HOST_DEBUG)
#include <Arduino.h>
#endif
#include <NimBLEDevice.h>
#include <esp_idf_version.h>
#include <esp_log.h>
#include <nvs.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <esp_random.h>
#include <vector>

namespace {
    using blekbd::internal::ConsumerBitmapInfo;
    using blekbd::internal::addrTypeStr;
    using blekbd::internal::disconnectReasonStr;
    using blekbd::internal::parseConsumerBitmapFromReportMap;
    using blekbd::internal::reportTypeStr;

    const NimBLEUUID UUID_GAP_SERVICE((uint16_t)0x1800);
    const NimBLEUUID UUID_DEVICE_NAME((uint16_t)0x2A00);
    const NimBLEUUID UUID_HID_SERVICE((uint16_t)0x1812);
    const NimBLEUUID UUID_REPORT_MAP((uint16_t)0x2A4B);
    const NimBLEUUID UUID_BOOT_KB_INPUT((uint16_t)0x2A22);
    const NimBLEUUID UUID_BOOT_KB_OUTPUT((uint16_t)0x2A32);
    const NimBLEUUID UUID_HID_REPORT((uint16_t)0x2A4D);
    const NimBLEUUID UUID_PROTOCOL_MODE((uint16_t)0x2A4E);
    const NimBLEUUID UUID_REPORT_REF((uint16_t)0x2908);

    const char* NVS_NAMESPACE = "blekbdhost";
    const char* NVS_ENV_SIG_KEY = "_env_sig";
    const char* TAG = "BleKbdHost";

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

    // Strip colons and normalize hex to lowercase to fit within NVS 15-char key limit (12 chars)
    void makeNvsKey(const NimBLEAddress& addr, char outKey[13]) {
        std::string s = addr.toString();
        int j = 0;
        for (char c : s) {
            if (c != ':' && j < 12) {
                if (c >= 'A' && c <= 'F') {
                    c = static_cast<char>(c - 'A' + 'a');
                }
                outKey[j++] = c;
            }
        }
        outKey[j] = '\0';
    }

    uint32_t nowMs() {
        return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    }
    
    bool hasNvsKey(nvs_handle_t handle, const NimBLEAddress& addr) {
        char key[13];
        makeNvsKey(addr, key);
        if (key[0] == '\0') return false;
        size_t len = 0;
        return nvs_get_str(handle, key, nullptr, &len) == ESP_OK;
    }

    bool isPeerInNvs(const NimBLEAddress& addr) {
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
            return false;
        }
        bool found = hasNvsKey(handle, addr);
        nvs_close(handle);
        return found;
    }

    // True only if bonded in NimBLE AND recorded in BleKbdHost's own NVS ledger
    bool isManagedPeerBonded(const NimBLEAddress& addr) {
        return isPeerBonded(addr) && isPeerInNvs(addr);
    }

    int countManagedBonds() {
        int total = NimBLEDevice::getNumBonds();
        if (total <= 0) return 0;
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
            return 0;
        }
        int managed = 0;
        for (int i = 0; i < total; i++) {
            if (hasNvsKey(handle, NimBLEDevice::getBondedAddress(i))) {
                managed++;
            }
        }
        nvs_close(handle);
        return managed;
    }

    bool getManagedBondedAddress(int managedIndex, NimBLEAddress& outAddr) {
        if (managedIndex < 0) return false;
        int total = NimBLEDevice::getNumBonds();
        if (total <= 0) return false;
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
            return false;
        }
        int cur = 0;
        bool found = false;
        for (int i = 0; i < total; i++) {
            NimBLEAddress candidate = NimBLEDevice::getBondedAddress(i);
            if (hasNvsKey(handle, candidate)) {
                if (cur == managedIndex) {
                    outAddr = candidate;
                    found = true;
                    break;
                }
                cur++;
            }
        }
        nvs_close(handle);
        return found;
    }

    int deleteManagedBonds() {
        int total = NimBLEDevice::getNumBonds();
        if (total <= 0) return 0;

        std::vector<NimBLEAddress> targets;
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
            for (int i = 0; i < total; i++) {
                NimBLEAddress addr = NimBLEDevice::getBondedAddress(i);
                if (hasNvsKey(handle, addr)) {
                    targets.push_back(addr);
                }
            }
            nvs_close(handle);
        }

        int deleted = 0;
        for (const auto& addr : targets) {
            bool ok = NimBLEDevice::deleteBond(addr);
            if (!ok) {
                ok = NimBLEDevice::deleteBond(toBaseAddress(addr));
            }
            if (ok) deleted++;
        }
        return deleted;
    }

    // Record managed keyboard in NVS ledger (stores "" for nameless keyboards; skips write if unchanged)
    void savePeerRecordToNvs(const NimBLEAddress& addr, const char* name) {
        const char* val = name ? name : "";
        char key[13];
        makeNvsKey(addr, key);
        if (key[0] == '\0') return;

        char existing[32] = {0};
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
            size_t len = sizeof(existing);
            esp_err_t err = nvs_get_str(handle, key, existing, &len);
            nvs_close(handle);
            if (err == ESP_OK && strcmp(existing, val) == 0) {
                return;
            }
        }

        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
            if (nvs_set_str(handle, key, val) == ESP_OK) {
                nvs_commit(handle);
            }
            nvs_close(handle);
        }
    }

    void loadPeerNameFromNvs(const NimBLEAddress& addr, char* outName, size_t maxLen) {
        if (!outName || maxLen == 0) return;
        outName[0] = '\0';
        char key[13];
        makeNvsKey(addr, key);
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
            size_t len = maxLen;
            if (nvs_get_str(handle, key, outName, &len) != ESP_OK) {
                outName[0] = '\0';
            }
            nvs_close(handle);
        }
    }
        
    void removePeerNameFromNvs(const NimBLEAddress& addr) {
        char key[13];
        makeNvsKey(addr, key);
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
            if (nvs_erase_key(handle, key) == ESP_OK) {
                nvs_commit(handle);
            }
            nvs_close(handle);
        }
    }

    void buildEnvSignature(char* out, size_t maxLen) {
#ifdef ARDUINO
        const char* fw = "ARD";
#else
        const char* fw = "IDF";
#endif
        snprintf(out, maxLen, "BkH1|%s|%s|%u",
                 fw,
                 esp_get_idf_version(),
                 static_cast<unsigned>(sizeof(struct ble_store_value_sec)));
    }

    void clearAllPeerNamesInNvs() {
        char sig[64];
        buildEnvSignature(sig, sizeof(sig));
        nvs_handle_t handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
            if (nvs_erase_all(handle) == ESP_OK) {
                nvs_set_str(handle, NVS_ENV_SIG_KEY, sig);
                nvs_commit(handle);
            }
            nvs_close(handle);
        }
    }

    // Purge stale bonds when flashing across incompatible frameworks/IDF versions
    bool ensureNvsEnvCompatible(bool allowFullBondPurge,
                                char* outStored, size_t storedLen,
                                char* outExpected, size_t expectedLen,
                                int& outPurgedBonds) {
        outStored[0] = '\0';
        outPurgedBonds = 0;
        buildEnvSignature(outExpected, expectedLen);

        nvs_handle_t handle;
        bool match = false;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
            size_t len = storedLen;
            if (nvs_get_str(handle, NVS_ENV_SIG_KEY, outStored, &len) == ESP_OK) {
                match = (strcmp(outStored, outExpected) == 0);
            }
            nvs_close(handle);
        }
        if (match) return false;

        if (allowFullBondPurge) {
            outPurgedBonds = NimBLEDevice::getNumBonds();
            if (outPurgedBonds > 0) {
                NimBLEDevice::deleteAllBonds();
            }
        } else {
            outPurgedBonds = deleteManagedBonds();
        }
        clearAllPeerNamesInNvs();
        return true;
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
    int candidateRssi = 0;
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
    std::atomic<bool> numLock{true}; // Default ON so numpad types digits out of the box
    std::atomic<bool> emitRelease{false};
    std::atomic<RawReportCallback> rawCallback{nullptr};
    std::atomic<DebugLogCallback> debugCallback{nullptr};

    std::atomic<bool> passcodePairing{false};
    std::atomic<uint32_t> activePasscode{0};
    std::atomic<bool> passcodeActive{false};
    std::atomic<bool> passcodePending{false};
    std::atomic<bool> passcodeTriggeredInConn{false};
    std::atomic<bool> peerWasBondedBeforeConn{false};

    // Deferred peripheral connection parameters while GATT/HID setup is running
    std::atomic<bool> deferConnParams{false};
    std::atomic<bool> hasDeferredParams{false};
    std::atomic<uint16_t> deferredItvlMin{0};
    std::atomic<uint16_t> deferredItvlMax{0};
    std::atomic<uint16_t> deferredLatency{0};
    std::atomic<uint16_t> deferredTimeout{0};

    bool started = false;
    bool pairingMode = false;
    char peerName[32] = {0};
    char connectedAddrStr[18] = {0};
    char connectedIdAddrStr[18] = {0};
    uint8_t prevKeys[10] = {0};      // Supports up to 10 simultaneous keys
    uint16_t prevConsumer = 0;       // Tracks active 16-bit Consumer Control usage (array mode)
    uint32_t prevConsumerBitmap = 0; // Tracks active Consumer Control bits (bitmap mode)

    ConsumerBitmapInfo consumerBitmap{};
    uint16_t consumerBitmapHandle = 0;

    Impl() {
        eventQueue = xQueueCreate(32, sizeof(KeyEvent));
        wakeSem = xSemaphoreCreateBinary();
    }

    ~Impl() {
        if (taskHandle) vTaskDelete(taskHandle);
        if (wakeSem) vSemaphoreDelete(wakeSem);
        if (eventQueue) vQueueDelete(eventQueue);
    }

    bool isDebugEnabled() const {
#ifdef BLE_KBD_HOST_DEBUG
        return true;
#else
        return debugCallback.load(std::memory_order_acquire) != nullptr;
#endif
    }

    void logf(const char* fmt, ...) const {
        auto cb = debugCallback.load(std::memory_order_acquire);
#ifndef BLE_KBD_HOST_DEBUG
        if (!cb) return;
#endif
        char buf[192];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);

        if (cb) {
            cb(buf);
        }
#ifdef BLE_KBD_HOST_DEBUG
        else {
#ifdef ARDUINO
            Serial.println(buf);
#else
            printf("%s\n", buf);
#endif
        }
#endif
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

    void clearPasscode() {
        passcodeActive.store(false, std::memory_order_release);
        passcodePending.store(false, std::memory_order_release);
        activePasscode.store(0, std::memory_order_release);
    }

    void clearDeferredConnParams() {
        deferConnParams.store(false, std::memory_order_release);
        hasDeferredParams.store(false, std::memory_order_release);
    }

    void abortConnectingIfNeeded() {
        if (started &&
            state.load(std::memory_order_acquire) == State::Connecting &&
            pClient && pClient->isConnected()) {
            pClient->disconnect();
        }
    }

    void checkAdvertisedDevice(const NimBLEAdvertisedDevice* advertisedDevice, bool isCompleteResult) {
        if (hasTarget.load(std::memory_order_acquire)) return;

        State cur = state.load(std::memory_order_acquire);
        bool match = false;

        if (cur == State::WaitingReconnect) {
            // Match bonded keyboards immediately even on initial packets (e.g., Directed Adv)
            match = isManagedPeerBonded(advertisedDevice->getAddress());
        } else if (cur == State::PairingScan && isCompleteResult) {
            // During new pairing, wait for complete Scan Response (onResult) to check HID UUID
            match = advertisedDevice->isAdvertisingService(UUID_HID_SERVICE);
        }

        if (match) {
            targetAddress = advertisedDevice->getAddress();
            candidateRssi = advertisedDevice->getRSSI();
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

    bool onConnParamsUpdateRequest(NimBLEClient* client, const ble_gap_upd_params* params) override {
        (void)client;
        if (!params) return true;

        if (deferConnParams.load(std::memory_order_acquire) && params->latency > 0) {
            deferredItvlMin.store(params->itvl_min, std::memory_order_relaxed);
            deferredItvlMax.store(params->itvl_max, std::memory_order_relaxed);
            deferredLatency.store(params->latency, std::memory_order_relaxed);
            deferredTimeout.store(params->supervision_timeout, std::memory_order_relaxed);
            hasDeferredParams.store(true, std::memory_order_release);

            logf("[BLE] ConnParams Req: Interval=%.2f..%.2fms, Latency=%u, Timeout=%ums -> Deferred (keep Latency=0)",
                 params->itvl_min * 1.25f,
                 params->itvl_max * 1.25f,
                 (unsigned)params->latency,
                 (unsigned)(params->supervision_timeout * 10));
            return false;
        }

        logf("[BLE] ConnParams Req: Interval=%.2f..%.2fms, Latency=%u, Timeout=%ums -> Accepted",
             params->itvl_min * 1.25f,
             params->itvl_max * 1.25f,
             (unsigned)params->latency,
             (unsigned)(params->supervision_timeout * 10));
        return true;
    }

    uint32_t onPassKeyDisplay(NimBLEConnInfo& connInfo) override {
        (void)connInfo;
        // Generate 6-digit passcode without leading zero (100000..999999)
        uint32_t code = 100000 + (esp_random() % 900000);
        passcodeTriggeredInConn.store(true, std::memory_order_release);
        activePasscode.store(code, std::memory_order_release);
        passcodeActive.store(true, std::memory_order_release);
        passcodePending.store(true, std::memory_order_release);
        logf("[SMP] Passcode Req  : %06lu (Peer=KeyboardOnly/KeyboardDisplay, MITM active)",
             (unsigned long)code);
        return code;
    }

    void onAuthenticationComplete(NimBLEConnInfo& connInfo) override {
        clearPasscode();
        bool enc  = connInfo.isEncrypted();
        bool auth = connInfo.isAuthenticated();
        bool bond = connInfo.isBonded();
        uint8_t keySize = connInfo.getSecKeySize();
        bool usedPasscode = passcodeTriggeredInConn.load(std::memory_order_acquire);
        bool wasPreBonded = peerWasBondedBeforeConn.load(std::memory_order_acquire);
        bool hostPasscode = passcodePairing.load(std::memory_order_acquire);

        const char* modeDesc = "Unknown";
        if (!enc) {
            modeDesc = "FAILED (Link Unencrypted)";
        } else if (usedPasscode && auth) {
            modeDesc = "Passcode Entry (MITM Protected, Peer=KeyboardOnly)";
        } else if (wasPreBonded && !usedPasscode) {
            modeDesc = auth ? "Saved Bond LTK Re-encryption (MITM Bond)"
                            : "Saved Bond LTK Re-encryption (Just Works Bond)";
        } else if (!auth) {
            modeDesc = hostPasscode
                ? "Just Works Fallback (Peer=NoInputNoOutput, Unauthenticated)"
                : "Just Works (Host=NoInputNoOutput, Unauthenticated)";
        } else {
            modeDesc = "Authenticated Pairing";
        }

        NimBLEAddress idAddr = connInfo.getIdAddress();
        logf("[SMP] Auth Complete : Encrypted=%d, Authenticated(MITM)=%d, Bonded=%d, KeySize=%u",
             enc ? 1 : 0, auth ? 1 : 0, bond ? 1 : 0, (unsigned)keySize);
        logf("[SMP] Effective Mode: %s", modeDesc);
        logf("[SMP] Identity Addr : %s (%s)",
             idAddr.toString().c_str(), addrTypeStr(idAddr.getType()));
    }

    void onDisconnect(NimBLEClient* client, int reason) override {
        (void)client;
        clearPasscode();
        clearDeferredConnParams();
        logf("[BLE] Disconnected  : reason=%d (0x%03X: %s)",
             reason, (unsigned)(reason & 0xFFF), disconnectReasonStr(reason));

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
            if (prevConsumerBitmap != 0) {
                for (size_t bit = 0; bit < consumerBitmap.usageCount && bit < 32; bit++) {
                    if ((prevConsumerBitmap & (1UL << bit)) != 0 && consumerBitmap.usages[bit] != 0) {
                        KeyEvent rel = makeConsumerRelease(consumerBitmap.usages[bit]);
                        xQueueSend(eventQueue, &rel, 0);
                    }
                }
            }
        }
        pLedOutChar = nullptr;
        connectedAddrStr[0] = '\0';
        connectedIdAddrStr[0] = '\0';
        memset(prevKeys, 0, sizeof(prevKeys));
        prevConsumer = 0;
        prevConsumerBitmap = 0;
        consumerBitmapHandle = 0;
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
        int bonds = countManagedBonds();

        if (bonds > 0) {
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
        logf("[BLE] PairingScan   : Active scan started (timeout=%lums)", (unsigned long)timeoutMs);
    }

    bool connectToTarget(const NimBLEAddress& addr, bool fromPairingScan) {
        clearPasscode();
        passcodeTriggeredInConn.store(false, std::memory_order_release);
        hasDeferredParams.store(false, std::memory_order_release);
        deferConnParams.store(true, std::memory_order_release);
        setState(State::Connecting);

        bool alreadyBonded = isPeerBonded(addr);
        if (fromPairingScan && alreadyBonded) {
            logf("[BLE] Clearing existing bond for %s before re-pairing", addr.toString().c_str());
            NimBLEDevice::deleteBond(addr);
            NimBLEDevice::deleteBond(toBaseAddress(addr));
            removePeerNameFromNvs(addr);
            alreadyBonded = false;
        }
        peerWasBondedBeforeConn.store(alreadyBonded, std::memory_order_release);

        logf("[BLE] Target Found  : name=\"%s\" addr=%s (%s) RSSI=%ddBm mode=%s",
             candidateName[0] ? candidateName : "(none)",
             addr.toString().c_str(),
             addrTypeStr(addr.getType()),
             candidateRssi,
             fromPairingScan ? "PairingScan" : "Reconnect");

        if (!pClient) {
            pClient = NimBLEDevice::createClient();
            pClient->setClientCallbacks(this, false);
            pClient->setConnectTimeout(6000);
        }

        bool connected = pClient->connect(addr);
        if (!connected && addr.getType() >= 2) {
            logf("[BLE] Retrying connect() with base address...");
            connected = pClient->connect(toBaseAddress(addr));
        }
        if (!connected) {
            clearPasscode();
            clearDeferredConnParams();
            logf("[BLE] connect() failed");
            if (!cancelPairRequested.load(std::memory_order_acquire) &&
                !unpairRequested.load(std::memory_order_acquire) &&
                !pairRequested.load(std::memory_order_acquire)) {
                lastError.store(Error::ConnectFailed, std::memory_order_release);
            }
            return false;
        }

        uint32_t linkUpMs = nowMs();
        if (isDebugEnabled()) {
            NimBLEConnInfo info = pClient->getConnInfo();
            logf("[BLE] Link Up       : MTU=%u, Interval=%.2fms, Latency=%u, Timeout=%ums",
                 (unsigned)pClient->getMTU(),
                 info.getConnInterval() * 1.25f,
                 (unsigned)info.getConnLatency(),
                 (unsigned)(info.getConnTimeout() * 10));
        }

        // Verify HID service (0x1812) exists before initiating pairing/encryption
        NimBLERemoteService* pHidSvc = pClient->getService(UUID_HID_SERVICE);
        if (!pHidSvc) {
            clearPasscode();
            clearDeferredConnParams();
            logf("[HID] Service 0x1812 not found; disconnecting");
            lastError.store(Error::NoHidService, std::memory_order_release);
            pClient->disconnect();
            return false;
        }

        // Encrypt and bond after confirming it is an HID device
        bool usePasscode = passcodePairing.load(std::memory_order_acquire);
        logf("[SMP] Requesting encryption (Host IO=%s, MITM=%d, PreBonded=%d)...",
             usePasscode ? "DisplayOnly" : "NoInputNoOutput",
             usePasscode ? 1 : 0,
             alreadyBonded ? 1 : 0);

        if (!pClient->secureConnection()) {
            clearPasscode();
            clearDeferredConnParams();
            logf("[SMP] secureConnection() failed or canceled");
            if (!cancelPairRequested.load(std::memory_order_acquire) &&
                !unpairRequested.load(std::memory_order_acquire) &&
                !pairRequested.load(std::memory_order_acquire)) {
                lastError.store(Error::AuthFailed, std::memory_order_release);
            }
            pClient->disconnect();
            return false;
        }
        clearPasscode();

        // Resolve device name (Advertised -> NVS Cache -> GAP 0x2A00 -> MAC address)
        const char* nameSrc = "Advertised";
        if (candidateName[0] != '\0') {
            strncpy(peerName, candidateName, sizeof(peerName) - 1);
            peerName[sizeof(peerName) - 1] = '\0';
        } else {
            loadPeerNameFromNvs(addr, peerName, sizeof(peerName));
            if (peerName[0] == '\0') {
                NimBLEAddress idAddr = pClient->getConnInfo().getIdAddress();
                if (idAddr.toString() != addr.toString()) {
                    loadPeerNameFromNvs(idAddr, peerName, sizeof(peerName));
                }
            }
            if (peerName[0] != '\0') {
                nameSrc = "NVS Cache";
            } else {
                NimBLERemoteService* pGap = pClient->getService(UUID_GAP_SERVICE);
                NimBLERemoteCharacteristic* pNameChr = pGap ? pGap->getCharacteristic(UUID_DEVICE_NAME) : nullptr;
                std::string gapName = (pNameChr && pNameChr->canRead()) ? pNameChr->readValue() : "";
                if (!gapName.empty()) {
                    strncpy(peerName, gapName.c_str(), sizeof(peerName) - 1);
                    peerName[sizeof(peerName) - 1] = '\0';
                    nameSrc = "GAP 0x2A00";
                } else {
                    std::string mac = addr.toString();
                    strncpy(peerName, mac.c_str(), sizeof(peerName) - 1);
                    peerName[sizeof(peerName) - 1] = '\0';
                    nameSrc = "MAC Fallback";
                }
            }
        }
        logf("[BLE] Device Name   : \"%s\" (source=%s)", peerName, nameSrc);

        auto notifyCb = [this](NimBLERemoteCharacteristic* pChr, uint8_t* pData, size_t len, bool isNotify) {
            (void)isNotify;
            this->handleNotify(pChr->getHandle(), pData, len);
        };

        int subscribedCount = 0;
        pLedOutChar = nullptr;
        const bool wantDebug = isDebugEnabled();

        // Reset report state and event queue before enabling notifications
        memset(prevKeys, 0, sizeof(prevKeys));
        prevConsumer = 0;
        prevConsumerBitmap = 0;
        consumerBitmap = ConsumerBitmapInfo{};
        consumerBitmapHandle = 0;
        xQueueReset(eventQueue);

        // 1. Read Report Map (0x2A4B) once like macOS/Windows and parse Consumer bitmap layout
        NimBLERemoteCharacteristic* pMap = pHidSvc->getCharacteristic(UUID_REPORT_MAP);
        if (pMap && pMap->canRead()) {
            auto mapVal = pMap->readValue();
            size_t mapLen = mapVal.size();
            const uint8_t* mapBytes = reinterpret_cast<const uint8_t*>(mapVal.data());
            logf("[HID] Report Map    : %u bytes (handle=0x%04X)",
                 (unsigned)mapLen, pMap->getHandle());
            if (wantDebug && mapLen > 0 && mapBytes) {
                char hexLine[80];
                for (size_t offset = 0; offset < mapLen; offset += 16) {
                    int pos = snprintf(hexLine, sizeof(hexLine), "[HID]   Map[%03u]:", (unsigned)offset);
                    size_t chunk = (mapLen - offset < 16) ? (mapLen - offset) : 16;
                    for (size_t k = 0; k < chunk && pos < (int)sizeof(hexLine) - 4; k++) {
                        pos += snprintf(hexLine + pos, sizeof(hexLine) - pos, " %02X", mapBytes[offset + k]);
                    }
                    logf("%s", hexLine);
                }
            }
            if (mapLen > 0 && mapBytes) {
                consumerBitmap = parseConsumerBitmapFromReportMap(mapBytes, mapLen);
                if (consumerBitmap.reportId >= 0 && consumerBitmap.byteLen > 0) {
                    logf("[HID] Consumer Map  : Bitmap on Report ID=%d (%u bits mapped, %u bytes)",
                         consumerBitmap.reportId,
                         (unsigned)consumerBitmap.usageCount,
                         (unsigned)consumerBitmap.byteLen);
                }
            }
        } else {
            logf("[HID] Report Map    : not readable");
        }

        // 2. Set Protocol Mode to Report Mode (0x01)
        NimBLERemoteCharacteristic* pProto = pHidSvc->getCharacteristic(UUID_PROTOCOL_MODE);
        if (pProto && (pProto->canWriteNoResponse() || pProto->canWrite())) {
            uint8_t reportMode = 0x01;
            bool ok = pProto->writeValue(&reportMode, 1, !pProto->canWriteNoResponse());
            if (wantDebug) {
                NimBLEConnInfo pInfo = pClient->getConnInfo();
                logf("[HID] Protocol Mode : Report Mode (0x01) -> %s (t=+%lums, Interval=%.2fms, Latency=%u)",
                     ok ? "OK" : "FAILED",
                     (unsigned long)(nowMs() - linkUpMs),
                     pInfo.getConnInterval() * 1.25f,
                     (unsigned)pInfo.getConnLatency());
            }
        } else {
            logf("[HID] Protocol Mode : 0x2A4E not present (t=+%lums)",
                 (unsigned long)(nowMs() - linkUpMs));
        }

        // 3. Inspect and subscribe to Notify-capable Input Reports (0x2A4D)
        const bool needBitmapRef = (consumerBitmap.reportId >= 0 && consumerBitmap.byteLen > 0);
        const auto& chars = pHidSvc->getCharacteristics(true);
        for (auto* pChr : chars) {
            if (!pChr->getUUID().equals(UUID_HID_REPORT)) continue;

            int repId = -1;
            int repType = -1;
            char props[32] = {0};

            // Read 0x2908 when debug logging is active, or on Notify chars when binding a Consumer bitmap Report ID
            if (wantDebug || (needBitmapRef && pChr->canNotify())) {
                if (wantDebug) {
                    int p = 0;
                    if (pChr->canRead())            p += snprintf(props + p, sizeof(props) - p, "R ");
                    if (pChr->canWrite())           p += snprintf(props + p, sizeof(props) - p, "W ");
                    if (pChr->canWriteNoResponse()) p += snprintf(props + p, sizeof(props) - p, "WNR ");
                    if (pChr->canNotify())          p += snprintf(props + p, sizeof(props) - p, "N ");
                    if (pChr->canIndicate())        p += snprintf(props + p, sizeof(props) - p, "I ");
                    if (p > 0 && props[p - 1] == ' ') props[p - 1] = '\0';
                }

                NimBLERemoteDescriptor* pRef = pChr->getDescriptor(UUID_REPORT_REF);
                if (pRef) {
                    auto refVal = pRef->readValue();
                    const uint8_t* raw = reinterpret_cast<const uint8_t*>(refVal.data());
                    if (refVal.size() >= 2) {
                        repId   = raw[0];
                        repType = raw[1];
                    }
                }
            }

            if (pChr->canNotify()) {
                if (needBitmapRef && repType == 1 && repId == consumerBitmap.reportId) {
                    consumerBitmapHandle = pChr->getHandle();
                }

                bool subOk = pChr->subscribe(true, notifyCb);
                if (subOk) {
                    subscribedCount++;
                }
                if (wantDebug) {
                    if (repId >= 0) {
                        logf("[HID] Char 0x2A4D   : handle=0x%04X [%s] Ref(0x2908): ID=%d Type=%s(%d) -> %s",
                             pChr->getHandle(), props, repId, reportTypeStr(repType), repType,
                             subOk ? "Subscribed" : "Subscribe FAILED");
                    } else {
                        logf("[HID] Char 0x2A4D   : handle=0x%04X [%s] Ref(0x2908): none -> %s",
                             pChr->getHandle(), props, subOk ? "Subscribed" : "Subscribe FAILED");
                    }
                }
            } else if (wantDebug) {
                if (repId >= 0) {
                    logf("[HID] Char 0x2A4D   : handle=0x%04X [%s] Ref(0x2908): ID=%d Type=%s(%d)",
                         pChr->getHandle(), props, repId, reportTypeStr(repType), repType);
                } else {
                    logf("[HID] Char 0x2A4D   : handle=0x%04X [%s] Ref(0x2908): none",
                         pChr->getHandle(), props);
                }
            }
        }

        // 4. Fallback to Boot Keyboard Input (0x2A22) only if no 0x2A4D found
        if (subscribedCount == 0) {
            NimBLERemoteCharacteristic* pBootIn = pHidSvc->getCharacteristic(UUID_BOOT_KB_INPUT);
            if (pBootIn && pBootIn->canNotify()) {
                if (pBootIn->subscribe(true, notifyCb)) {
                    subscribedCount++;
                    logf("[HID] Fallback      : Subscribed to Boot Keyboard Input (0x2A22, handle=0x%04X)",
                         pBootIn->getHandle());
                }
            }
        }

        NimBLERemoteCharacteristic* pBootOut = pHidSvc->getCharacteristic(UUID_BOOT_KB_OUTPUT);
        if (pBootOut && (pBootOut->canWrite() || pBootOut->canWriteNoResponse())) {
            pLedOutChar = pBootOut;
        }
        if (wantDebug) {
            NimBLEConnInfo endInfo = pClient->getConnInfo();
            logf("[HID] Summary       : Subscribed=%d, BootLedOut(0x2A32)=%s (t=+%lums)",
                 subscribedCount,
                 pLedOutChar ? "found" : "none",
                 (unsigned long)(nowMs() - linkUpMs));
            logf("[BLE] Link After HID: Interval=%.2fms, Latency=%u, Timeout=%ums",
                 endInfo.getConnInterval() * 1.25f,
                 (unsigned)endInfo.getConnLatency(),
                 (unsigned)(endInfo.getConnTimeout() * 10));
        }

        // 5. Disconnect and fail if no characteristics were subscribed
        if (subscribedCount == 0) {
            clearDeferredConnParams();
            NimBLEAddress peerAddr = pClient->getPeerAddress();
            NimBLEAddress idAddr = pClient->getConnInfo().getIdAddress();
            lastError.store(Error::SubscribeFailed, std::memory_order_release);
            pClient->disconnect();
            if (fromPairingScan) {
                NimBLEDevice::deleteBond(peerAddr);
                NimBLEDevice::deleteBond(toBaseAddress(peerAddr));
                NimBLEDevice::deleteBond(idAddr);
                NimBLEDevice::deleteBond(toBaseAddress(idAddr));
                NimBLEDevice::deleteBond(addr);
                NimBLEDevice::deleteBond(toBaseAddress(addr));
            }
            return false;
        }

        // Restore peripheral's preferred power-saving connection parameters now that GATT setup is done
        deferConnParams.store(false, std::memory_order_release);
        if (hasDeferredParams.exchange(false, std::memory_order_acq_rel)) {
            uint16_t minItvl = deferredItvlMin.load(std::memory_order_relaxed);
            uint16_t maxItvl = deferredItvlMax.load(std::memory_order_relaxed);
            uint16_t lat     = deferredLatency.load(std::memory_order_relaxed);
            uint16_t tout    = deferredTimeout.load(std::memory_order_relaxed);
            bool updOk = pClient->updateConnParams(minItvl, maxItvl, lat, tout);
            logf("[BLE] ConnParams    : Restored Interval=%.2f..%.2fms, Latency=%u, Timeout=%ums -> %s",
                 minItvl * 1.25f,
                 maxItvl * 1.25f,
                 (unsigned)lat,
                 (unsigned)(tout * 10),
                 updOk ? "Requested" : "FAILED");
        }

        NimBLEAddress idAddr = pClient->getConnInfo().getIdAddress();
        std::string addrStr = addr.toString();
        std::string idAddrStr = idAddr.toString();
        const char* nameToStore = (strcmp(nameSrc, "MAC Fallback") == 0) ? "" : peerName;
        savePeerRecordToNvs(addr, nameToStore);
        if (idAddrStr != "00:00:00:00:00:00" && idAddrStr != addrStr) {
            savePeerRecordToNvs(idAddr, nameToStore);
        }

        strncpy(connectedAddrStr, addrStr.c_str(), sizeof(connectedAddrStr) - 1);
        connectedAddrStr[sizeof(connectedAddrStr) - 1] = '\0';
        if (idAddrStr != "00:00:00:00:00:00") {
            strncpy(connectedIdAddrStr, idAddrStr.c_str(), sizeof(connectedIdAddrStr) - 1);
            connectedIdAddrStr[sizeof(connectedIdAddrStr) - 1] = '\0';
        } else {
            connectedIdAddrStr[0] = '\0';
        }

        logf("[BLE] Ready         : Connected to \"%s\" [%s]", peerName, connectedAddrStr);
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

        // Bitmap-encoded Consumer Control report (e.g., Logitech K250 Report ID=5)
        bool isBitmapConsumer = false;
        if (consumerBitmap.byteLen > 0 && consumerBitmap.byteLen <= 4 && length == consumerBitmap.byteLen) {
            if (consumerBitmapHandle != 0) {
                isBitmapConsumer = (handle == consumerBitmapHandle);
            } else if (!consumerBitmap.hasArrayConsumer) {
                isBitmapConsumer = true;
            }
        }
        if (isBitmapConsumer) {
            uint32_t mask = 0;
            for (size_t k = 0; k < length; k++) {
                mask |= static_cast<uint32_t>(pData[k]) << (8 * k);
            }
            if (mask != prevConsumerBitmap) {
                uint32_t prev = prevConsumerBitmap;
                if (wantRelease) {
                    for (size_t bit = 0; bit < consumerBitmap.usageCount && bit < 32; bit++) {
                        uint32_t flag = (1UL << bit);
                        if ((prev & flag) != 0 && (mask & flag) == 0 && consumerBitmap.usages[bit] != 0) {
                            KeyEvent rel = makeConsumerRelease(consumerBitmap.usages[bit]);
                            xQueueSend(eventQueue, &rel, 0);
                        }
                    }
                }
                for (size_t bit = 0; bit < consumerBitmap.usageCount && bit < 32; bit++) {
                    uint32_t flag = (1UL << bit);
                    if ((prev & flag) == 0 && (mask & flag) != 0 && consumerBitmap.usages[bit] != 0) {
                        KeyEvent ev = decodeConsumer(consumerBitmap.usages[bit]);
                        xQueueSend(eventQueue, &ev, 0);
                    }
                }
                prevConsumerBitmap = mask;
            }
            return;
        }

        // 2-byte Array-encoded Consumer Control report (Usage Page 0x0C, little-endian 16-bit Usage ID)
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

        uint8_t modifier = pData[0];
        size_t keyOffset = 0;
        size_t keyCount  = 0;

        if (length == 7) {
            // 7-byte format without reserved byte (e.g., Logitech K250): [Mod, Key1..Key6]
            keyOffset = 1;
            keyCount  = 6;
        } else if (length == 8) {
            // Standard 8-byte format: [Mod, Reserved, Key1..Key6]
            keyOffset = 2;
            keyCount  = 6;
        } else if (length == 11) {
            // 11-byte format (e.g., Buffalo): [Mod, Key1..Key10]
            keyOffset = 1;
            keyCount  = 10;
        } else {
            // Ignore vendor-specific reports (e.g., 19-byte Logitech HID++ on ID=17)
            return;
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
                if (key == 0x53) {
                    bool nextNum = !numLock.load(std::memory_order_acquire);
                    numLock.store(nextNum, std::memory_order_release);
                    logf("[HID] NumLock       : toggled -> %s", nextNum ? "ON" : "OFF");
                }
                KeyEvent ev = decodeKey(modifier, key);
                xQueueSend(eventQueue, &ev, 0);
            }
        }

        memset(prevKeys, 0, sizeof(prevKeys));
        memcpy(prevKeys, &pData[keyOffset], keyCount);
    }

    KeyEvent decodeConsumer(uint16_t usage) const {
        return blekbd::internal::decodeConsumer(usage);
    }

    KeyEvent makeConsumerRelease(uint16_t usage) const {
        return blekbd::internal::makeConsumerRelease(usage);
    }

    KeyEvent decodeKey(uint8_t modifier, uint8_t keycode) const {
        return blekbd::internal::decodeKey(
            modifier,
            keycode,
            layout.load(std::memory_order_acquire),
            numLock.load(std::memory_order_acquire));
    }

    KeyEvent makeKeyRelease(uint8_t modifier, uint8_t keycode) const {
        return blekbd::internal::makeKeyRelease(
            modifier,
            keycode,
            layout.load(std::memory_order_acquire),
            numLock.load(std::memory_order_acquire));
    }

    static void workerTask(void* arg) {
        auto* self = static_cast<Impl*>(arg);
        self->enterDefaultStandby();

        while (true) {
            xSemaphoreTake(self->wakeSem, pdMS_TO_TICKS(500));

            // 1. Handle unpair all request
            if (self->unpairRequested.exchange(false, std::memory_order_acq_rel)) {
                self->logf("[BLE] Unpairing all saved keyboards...");
                self->stopScan();
                if (self->pClient && self->pClient->isConnected()) {
                    self->pClient->disconnect();
                    for (int i = 0; i < 20 && self->pClient->isConnected(); i++) {
                        vTaskDelay(pdMS_TO_TICKS(10));
                    }
                }
                self->disconnectedFlag.store(false, std::memory_order_release);
                int removed = deleteManagedBonds();
                clearAllPeerNamesInNvs();
                self->logf("[BLE] Unpaired %d managed keyboard bond(s)", removed);
                self->peerName[0] = '\0';
                self->connectedAddrStr[0] = '\0';
                self->connectedIdAddrStr[0] = '\0';
                self->lastError.store(Error::None, std::memory_order_release);
                vTaskDelay(pdMS_TO_TICKS(100));
                self->enterDefaultStandby();
                self->stateChanged.store(true, std::memory_order_release);
                continue;
            }

            // 2. Handle pairing cancel request
            if (self->cancelPairRequested.exchange(false, std::memory_order_acq_rel)) {
                self->logf("[BLE] Pairing canceled by user");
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

                    // Skip retry delay if aborted by cancel, unpair, or a new pairing request
                    if (self->cancelPairRequested.load(std::memory_order_acquire) ||
                        self->unpairRequested.load(std::memory_order_acquire) ||
                        self->pairRequested.load(std::memory_order_acquire)) {
                        continue;
                    }

                    // Resume pairing scan if time remains; otherwise return to default standby
                    TickType_t deadline = self->pairingDeadlineTick.load(std::memory_order_acquire);
                    if (wasPairing && (int32_t)(deadline - xTaskGetTickCount()) > 0) {
                        self->setState(State::PairingScan);
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        NimBLEScan* pScan = NimBLEDevice::getScan();
                        pScan->clearResults();
                        pScan->start(0, false, true);
                    } else {
                        self->setState(countManagedBonds() > 0 ? State::WaitingReconnect : State::Idle);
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
                    self->logf("[BLE] PairingScan timed out");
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

    bool usePasscode = impl_->passcodePairing.load(std::memory_order_acquire);
    if (initBleStack) {
        NimBLEDevice::init(hostName);
        NimBLEDevice::setSecurityAuth(true, usePasscode, true);
        NimBLEDevice::setSecurityIOCap(
            usePasscode ? BLE_HS_IO_DISPLAY_ONLY : BLE_HS_IO_NO_INPUT_OUTPUT);
        NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
        NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    }

    char storedSig[64];
    char expectedSig[64];
    int purgedBonds = 0;
    if (ensureNvsEnvCompatible(initBleStack,
                               storedSig, sizeof(storedSig),
                               expectedSig, sizeof(expectedSig),
                               purgedBonds)) {
        ESP_LOGI(TAG, "NVS ledger initialized/reset: \"%s\" -> \"%s\" (purged %d bonds)",
                 storedSig[0] ? storedSig : "(none)", expectedSig, purgedBonds);
        impl_->logf("[NVS] Initialized/reset ledger: \"%s\" -> \"%s\" (purged %d bonds)",
                    storedSig[0] ? storedSig : "(none)", expectedSig, purgedBonds);
    } else {
        int managedNow = countManagedBonds();
        ESP_LOGI(TAG, "NVS ledger reused (sig=\"%s\", managedBonds=%d)",
                 expectedSig, managedNow);
        impl_->logf("[NVS] Reused existing ledger (sig=\"%s\", managedBonds=%d)",
                    expectedSig, managedNow);
    }
    
    impl_->logf("[BLE] Host Security : initStack=%d, IO=%s, Bond=1, MITM=%d, SC=1, SavedBonds=%d (Total=%d)",
                initBleStack ? 1 : 0,
                usePasscode ? "DisplayOnly" : "NoInputNoOutput",
                usePasscode ? 1 : 0,
                countManagedBonds(),
                NimBLEDevice::getNumBonds());

    // Pre-create client before workerTask starts so disconnect() is thread-safe during Connecting
    impl_->pClient = NimBLEDevice::createClient();
    impl_->pClient->setClientCallbacks(impl_, false);
    impl_->pClient->setConnectTimeout(6000);

    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setScanCallbacks(impl_, false);

    xTaskCreate(Impl::workerTask, "BleKbTask", 6144, impl_, 1, &impl_->taskHandle);
}

void BleKbdHost::setPasscodePairing(bool enable) {
    impl_->passcodePairing.store(enable, std::memory_order_release);
}

bool BleKbdHost::getPasscodePairing() const {
    return impl_->passcodePairing.load(std::memory_order_acquire);
}

void BleKbdHost::startPairing(uint32_t timeoutMs) {
    impl_->pairingReqTimeoutMs.store(timeoutMs, std::memory_order_release);
    impl_->pairRequested.store(true, std::memory_order_release);
    impl_->abortConnectingIfNeeded();
    impl_->notifyWorker();
}

void BleKbdHost::cancelPairing() {
    impl_->cancelPairRequested.store(true, std::memory_order_release);
    impl_->abortConnectingIfNeeded();
    impl_->notifyWorker();
}

void BleKbdHost::requestUnpair() {
    impl_->unpairRequested.store(true, std::memory_order_release);
    impl_->abortConnectingIfNeeded();
    impl_->notifyWorker();
}

bool BleKbdHost::hasSavedBond() const {
    return impl_->started && countManagedBonds() > 0;
}

int BleKbdHost::getPairedCount() const {
    if (!impl_->started) return 0;
    return countManagedBonds();
}

bool BleKbdHost::getPairedDevice(int index, PairedDevice& outDevice) const {
    memset(&outDevice, 0, sizeof(outDevice));
    if (!impl_->started) return false;

    NimBLEAddress bondAddr{};
    if (!getManagedBondedAddress(index, bondAddr)) return false;

    std::string addrStr = bondAddr.toString();
    strncpy(outDevice.address, addrStr.c_str(), sizeof(outDevice.address) - 1);

    loadPeerNameFromNvs(bondAddr, outDevice.name, sizeof(outDevice.name));
    outDevice.connected = isConnected() &&
        (strcmp(impl_->connectedAddrStr, outDevice.address) == 0 ||
         strcmp(impl_->connectedIdAddrStr, outDevice.address) == 0);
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

bool BleKbdHost::pollPasscode(uint32_t& outPasscode) {
    if (impl_->passcodePending.exchange(false, std::memory_order_acq_rel)) {
        outPasscode = impl_->activePasscode.load(std::memory_order_acquire);
        return true;
    }
    return false;
}

bool BleKbdHost::getActivePasscode(uint32_t& outPasscode) const {
    if (impl_->passcodeActive.load(std::memory_order_acquire)) {
        outPasscode = impl_->activePasscode.load(std::memory_order_acquire);
        return true;
    }
    return false;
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

void BleKbdHost::setNumLock(bool enable) {
    impl_->numLock.store(enable, std::memory_order_release);
}

bool BleKbdHost::getNumLock() const {
    return impl_->numLock.load(std::memory_order_acquire);
}

void BleKbdHost::setRawReportCallback(RawReportCallback cb) {
    impl_->rawCallback.store(cb, std::memory_order_release);
}

void BleKbdHost::setDebugLogCallback(DebugLogCallback cb) {
    impl_->debugCallback.store(cb, std::memory_order_release);
}