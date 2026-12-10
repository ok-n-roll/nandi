#include "BleLock.h"
#include "Config.h"
#include "DebugManager.h"
#include "Logger.h"
#include <string.h>
#include <esp_bt_main.h>
#include <esp_gap_ble_api.h>

namespace {
const uint8_t KEYBOARD_REPORT_MAP[] = {
  0x05, 0x01,        // Usage Page (Generic Desktop)
  0x09, 0x06,        // Usage (Keyboard)
  0xA1, 0x01,        // Collection (Application)
  0x85, 0x01,        //   Report ID (1)
  0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
  0x19, 0xE0,        //   Usage Minimum (Keyboard LeftControl)
  0x29, 0xE7,        //   Usage Maximum (Keyboard Right GUI)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x01,        //   Logical Maximum (1)
  0x75, 0x01,        //   Report Size (1)
  0x95, 0x08,        //   Report Count (8)
  0x81, 0x02,        //   Input (Data,Var,Abs)
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x08,        //   Report Size (8)
  0x81, 0x01,        //   Input (Const,Array,Abs)
  0x95, 0x05,        //   Report Count (5)
  0x75, 0x01,        //   Report Size (1)
  0x05, 0x08,        //   Usage Page (LEDs)
  0x19, 0x01,        //   Usage Minimum (Num Lock)
  0x29, 0x05,        //   Usage Maximum (Kana)
  0x91, 0x02,        //   Output (Data,Var,Abs)
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x03,        //   Report Size (3)
  0x91, 0x01,        //   Output (Const,Array,Abs)
  0x95, 0x06,        //   Report Count (6)
  0x75, 0x08,        //   Report Size (8)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x65,        //   Logical Maximum (101)
  0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
  0x19, 0x00,        //   Usage Minimum (Reserved)
  0x29, 0x65,        //   Usage Maximum (Keyboard Application)
  0x81, 0x00,        //   Input (Data,Array,Abs)
  0xC0               // End Collection
};
}

class RelayServerCallbacks : public BLEServerCallbacks {
  BleLock &_lock;
public:
  explicit RelayServerCallbacks(BleLock &lock) : _lock(lock) {}

  void onConnect(BLEServer *server, esp_ble_gatts_cb_param_t *param) override {
    BleLock::BleConn *conn =
        _lock.addConn(param->connect.conn_id, param->connect.remote_bda);
    if (conn == nullptr) {
      logLine("Rejecting BLE connection: connection table is full");
      server->disconnect(param->connect.conn_id);
      return;
    }

    const String peerAddress =
        BleLock::addressToString(param->connect.remote_bda);
    const String peerIrk = _lock.findPeerIrk(param->connect.remote_bda);
    conn->firstOwner = !_lock._ownerIsSet;
    conn->waitingAuth = true;
    conn->authStartedMs = millis();

    debug.event(DIAG_EVENT_BLE_CONNECT, param->connect.conn_id);
    logLine("BLE connected. connId=" + String(param->connect.conn_id) +
            ", peer=" + peerAddress +
            ", peerIrk=" + (peerIrk.length() > 0 ? "yes" : "no") +
            ", ownerSet=" + (_lock._ownerIsSet ? "yes" : "no") +
            ", ownerIrk=" + (_lock._ownerIrkIsSet ? "yes" : "no"));
    _lock.dumpBondList("onConnect");

    bool knownOwner = false;
    if (_lock._ownerIsSet) {
      _lock.learnOwnerFromSingleBond("before owner check");
      knownOwner = _lock.isOwnerIdentity(peerAddress, peerIrk);
      if (knownOwner && !_lock._ownerIrkIsSet && peerIrk.length() > 0) {
        _lock.saveOwnerIdentity(_lock._ownerAddress, peerIrk);
      }
    }

    _lock.refreshConnectionState();

    // Keep advertising after the first link. The phone needs one connection
    // for the HID ignition key and a second one for the Web Bluetooth admin
    // page; the ESP32 is configured for three concurrent BLE links.
    if (server->getConnectedCount() < BleLock::MAX_BLE_CONNS) {
      _lock._restartAdvertising = true;
    }

    if (!_lock._ownerAuthenticated && !_lock._relayOffGraceActive) {
      _lock._relay.set(false);
    }

    if (!_lock._ownerIsSet) {
      logLine("No owner saved. Waiting for iPhone pairing/authentication "
              "before enabling relay.");
    } else if (knownOwner) {
      logLine("Known owner connected. Waiting for authentication. "
              "Admin links are allowed in addition to the HID link.");
    } else {
      logLine("Unknown BLE device connected. Relay stays OFF; waiting for "
              "authentication before reject.");
    }

    // Ask the phone to encrypt this link. For a bonded owner this is silent
    // and reuses the stored keys; it also lets the second (admin) link from
    // the same phone prove that it belongs to the owner.
    if (!_lock._ownerIsSet || knownOwner) {
      esp_ble_set_encryption(param->connect.remote_bda, ESP_BLE_SEC_ENCRYPT);
    }
  }

  void onDisconnect(BLEServer *server, esp_ble_gatts_cb_param_t *param) override {
    const bool ownerBefore = _lock._ownerAuthenticated;
    _lock.removeConn(param->disconnect.conn_id);
    _lock.refreshConnectionState();

    const bool lostOwner = ownerBefore && !_lock._ownerAuthenticated;
    const bool keepRelayOnTemporarily = lostOwner && _lock._relay.isOn();
    debug.event(DIAG_EVENT_BLE_DISCONNECT, keepRelayOnTemporarily ? 1 : 0);

    if (keepRelayOnTemporarily) {
      _lock._relayOffGraceActive = true;
      _lock._relayGraceKeepLogged = false;
      _lock._relayOffAtMs = millis() + RELAY_OFF_GRACE_MS;
      logLine("BLE owner link lost. Relay stays ON for " +
              String(RELAY_OFF_GRACE_MS / 1000) + " seconds.");
    } else if (!_lock._ownerAuthenticated && !_lock._relayOffGraceActive) {
      _lock._relay.set(false);
      logLine("BLE disconnected. Relay OFF.");
    } else if (_lock._ownerAuthenticated) {
      logLine("BLE link closed. Owner still connected on another link.");
    }

    _lock.learnOwnerFromSingleBond("onDisconnect");
    _lock.dumpBondList("onDisconnect");
    if (!_lock._bleConnected) {
      _lock._restartAdvertising = true;
    }
  }
};

class RelaySecurityCallbacks : public BLESecurityCallbacks {
  BleLock &_lock;
public:
  explicit RelaySecurityCallbacks(BleLock &lock) : _lock(lock) {}

  uint32_t onPassKeyRequest() override { return 0; }
  void onPassKeyNotify(uint32_t passKey) override { Serial.print("BLE passkey: "); Serial.println(passKey); }
  bool onSecurityRequest() override { return true; }
  bool onConfirmPIN(uint32_t pin) override { Serial.print("BLE confirm PIN: "); Serial.println(pin); return true; }

  void onAuthenticationComplete(esp_ble_auth_cmpl_t auth) override {
    const String peerAddress = BleLock::addressToString(auth.bd_addr);
    const String peerIrk = _lock.findPeerIrk(auth.bd_addr);
    BleLock::BleConn *conn = _lock.findConn(auth.bd_addr);
    logLine("BLE auth complete. peer=" + peerAddress +
            ", success=" + (auth.success ? String("yes") : String("no")) +
            ", failReason=" + String((int)auth.fail_reason) +
            ", authMode=0x" + String(auth.auth_mode, HEX) +
            ", peerIrk=" + (peerIrk.length() > 0 ? "yes" : "no"));
    _lock.dumpBondList("onAuthenticationComplete");

    if (conn == nullptr) {
      logLine("BLE auth event for a connection that is no longer active.");
      return;
    }

    if (!auth.success) {
      logLine("BLE authentication failed: " + peerAddress);
      debug.event(DIAG_EVENT_BLE_AUTH_FAIL, auth.fail_reason);
      conn->owner = false;
      conn->waitingAuth = false;
      conn->pendingDisconnect = true;
      _lock.refreshConnectionState();
      if (!_lock._ownerAuthenticated && !_lock._relayOffGraceActive) {
        _lock._relay.set(false);
      }
      return;
    }

    logLine("BLE authenticated: " + peerAddress);
    debug.event(DIAG_EVENT_BLE_AUTH_OK, auth.auth_mode);

    bool becameOwner = false;
    if (!_lock._ownerIsSet) {
      if (!_lock.saveOwnerFromBondedPeer(auth.bd_addr, peerAddress,
                                         "first owner auth")) {
        _lock.saveOwnerIdentity(peerAddress, peerIrk);
      }
      becameOwner = true;
      logLine("First paired phone became owner.");
    } else {
      _lock.learnOwnerFromSingleBond("auth complete");
      becameOwner = _lock.isOwnerIdentity(peerAddress, peerIrk);
      if (becameOwner && !_lock._ownerIrkIsSet && peerIrk.length() > 0) {
        _lock.saveOwnerIdentity(_lock._ownerAddress, peerIrk);
      }
    }

    if (becameOwner) {
      conn->owner = true;
      conn->waitingAuth = false;
      conn->pendingDisconnect = false;
      _lock.refreshConnectionState();
      _lock._relayOffGraceActive = false;
      _lock._relayGraceKeepLogged = false;
      _lock._relay.set(true);
      _lock.removeNonOwnerBonds();
      logLine("Owner authenticated. Relay ON.");
      return;
    }

    logLine("Unauthorized BLE device rejected: " + peerAddress);
    conn->owner = false;
    conn->waitingAuth = false;
    conn->pendingDisconnect = true;
    _lock.refreshConnectionState();
    if (!_lock._ownerAuthenticated && !_lock._relayOffGraceActive) {
      _lock._relay.set(false);
    }
    _lock.removeBond(auth.bd_addr);
  }
};

BleLock::BleLock(const char *deviceName, int clearOwnerPin, uint32_t ownerResetVersion, RelayController &relay)
  : _deviceName(deviceName), _clearOwnerPin(clearOwnerPin), _ownerResetVersion(ownerResetVersion), _relay(relay) {}

void BleLock::begin() {
  pinMode(_clearOwnerPin, INPUT_PULLUP);

  _prefs.begin("relay-lock", false);
  loadOwner();
  bool autoClearOwner = _prefs.getUInt("resetVer", 0) != _ownerResetVersion;
  if (autoClearOwner) {
    logLine("New owner reset version detected. Owner and BLE bonds will be cleared once.");
    _prefs.remove("owner");
    _prefs.remove("irk");
    _ownerAddress = "";
    _ownerIrk = "";
    _ownerIsSet = false;
    _ownerIrkIsSet = false;
  }

  setupBle();

  if (autoClearOwner) {
    clearOwnerAndBonds();
    _prefs.putUInt("resetVer", _ownerResetVersion);
  } else if (digitalRead(_clearOwnerPin) == LOW) {
    Serial.println("BOOT/GPIO0 is LOW. Clearing owner in 3 seconds...");
    delay(3000);
    if (digitalRead(_clearOwnerPin) == LOW) {
      clearOwnerAndBonds();
      _prefs.putUInt("resetVer", _ownerResetVersion);
    }
  }

  finishOwnerSetup();
}

void BleLock::loop() {
  const unsigned long now = millis();

  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    BleConn &conn = _conns[i];
    if (!conn.active) {
      continue;
    }

    if (conn.pendingDisconnect) {
      logLine("Disconnecting BLE connId=" + String(conn.connId) +
              ", peer=" + addressToString(conn.bda));
      conn.pendingDisconnect = false;
      if (_bleServer != nullptr) {
        _bleServer->disconnect(conn.connId);
      }
      continue;
    }

    if (conn.waitingAuth &&
        now - conn.authStartedMs >
            (conn.firstOwner ? FIRST_OWNER_AUTH_TIMEOUT_MS
                             : UNKNOWN_AUTH_TIMEOUT_MS)) {
      conn.waitingAuth = false;
      conn.pendingDisconnect = true;
      logLine("BLE authentication timeout. Rejecting connId=" +
              String(conn.connId) + ", peer=" + addressToString(conn.bda));
    }
  }

  if (_restartAdvertising) {
    _restartAdvertising = false;
    delay(100);
    debug.event(DIAG_EVENT_BLE_ADVERTISING, 0);
    startAdvertising();
  }

  static unsigned long lastAdvCheck = 0;
  if (!_bleConnected && millis() - lastAdvCheck > 5000) {
    lastAdvCheck = millis();
    startAdvertising();
  }

  if (_relayOffGraceActive && millis() >= _relayOffAtMs) {
    if (_moving) {
      _relayOffAtMs = millis() + RELAY_OFF_GRACE_MS;
      if (!_relayGraceKeepLogged) {
        _relayGraceKeepLogged = true;
        debug.event(DIAG_EVENT_RELAY_GRACE, 1);
      }
      logLine("BLE link lost, but bike is moving. Keeping relay ON for another " +
              String(RELAY_OFF_GRACE_MS / 1000) + " seconds.");
    } else {
      _relayOffGraceActive = false;
      _relayGraceKeepLogged = false;
      _relay.set(false);
      debug.event(DIAG_EVENT_RELAY_GRACE, 0);
      logLine("Relay OFF after BLE disconnect grace timeout.");
    }
  }

  if (!_ownerAuthenticated && !_relayOffGraceActive) {
    _relay.set(false);
  }
}

void BleLock::enableRecoveryGrace(const char *reason) {
  if (!_ownerIsSet) {
    logLine(String("Relay recovery skipped: no owner saved (") + reason + ")");
    _relay.set(false);
    return;
  }

  _ownerAuthenticated = false;
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    _conns[i].owner = false;
  }
  refreshConnectionState();
  _relayOffGraceActive = true;
  _relayGraceKeepLogged = false;
  _relayOffAtMs = millis() + RELAY_RECOVERY_GRACE_MS;
  _relay.set(true);
  debug.event(DIAG_EVENT_RELAY_RESTORE,
              (uint32_t)debug.resetReason());
  logLine(String("Relay restored after ") + reason +
          ". Waiting for owner BLE reconnect for " +
          String(RELAY_RECOVERY_GRACE_MS / 1000) + " seconds.");
}

void BleLock::setMoving(bool moving) {
  _moving = moving;
}

BleLock::BleConn *BleLock::findConn(uint16_t connId) {
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    if (_conns[i].active && _conns[i].connId == connId) {
      return &_conns[i];
    }
  }
  return nullptr;
}

const BleLock::BleConn *BleLock::findConn(uint16_t connId) const {
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    if (_conns[i].active && _conns[i].connId == connId) {
      return &_conns[i];
    }
  }
  return nullptr;
}

BleLock::BleConn *BleLock::findConn(const uint8_t *bda) {
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    if (_conns[i].active && memcmp(_conns[i].bda, bda, 6) == 0) {
      return &_conns[i];
    }
  }
  return nullptr;
}

BleLock::BleConn *BleLock::addConn(uint16_t connId, const uint8_t *bda) {
  BleConn *existing = findConn(connId);
  if (existing != nullptr) {
    memcpy(existing->bda, bda, 6);
    return existing;
  }

  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    if (!_conns[i].active) {
      _conns[i] = BleConn();
      _conns[i].active = true;
      _conns[i].connId = connId;
      memcpy(_conns[i].bda, bda, 6);
      refreshConnectionState();
      return &_conns[i];
    }
  }
  return nullptr;
}

void BleLock::removeConn(uint16_t connId) {
  BleConn *conn = findConn(connId);
  if (conn == nullptr) {
    return;
  }
  conn->active = false;
  conn->owner = false;
  conn->pendingDisconnect = false;
  conn->waitingAuth = false;
  refreshConnectionState();
}

void BleLock::refreshConnectionState() {
  bool anyConnected = false;
  bool anyOwner = false;
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    if (!_conns[i].active) {
      continue;
    }
    anyConnected = true;
    if (_conns[i].owner) {
      anyOwner = true;
    }
  }
  _bleConnected = anyConnected;
  _ownerAuthenticated = anyOwner;
}

bool BleLock::isOwnerConnection(uint16_t connId) const {
  const BleConn *conn = findConn(connId);
  return conn != nullptr && conn->owner;
}

bool BleLock::isOwnerConnection(const uint8_t *bda) const {
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    if (_conns[i].active && memcmp(_conns[i].bda, bda, 6) == 0) {
      return _conns[i].owner;
    }
  }
  return false;
}

void BleLock::setupBle() {
  BLEDevice::init(_deviceName);

  BLESecurity *security = new BLESecurity();
  security->setCapability(ESP_IO_CAP_NONE);
  security->setAuthenticationMode(true, false, true);
  security->setForceAuthentication(true);
  security->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
  security->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
  BLEDevice::setSecurityCallbacks(new RelaySecurityCallbacks(*this));

  _bleServer = BLEDevice::createServer();
  _bleServer->setCallbacks(new RelayServerCallbacks(*this));

  _hidDevice = new BLEHIDDevice(_bleServer);
  _keyboardInput = _hidDevice->inputReport(1);
  _hidDevice->outputReport(1);
  _hidDevice->manufacturer();
  _hidDevice->manufacturer("ESP32");
  _hidDevice->pnp(0x02, 0xE502, 0xA111, 0x0210);
  _hidDevice->hidInfo(0x00, 0x02);
  _hidDevice->reportMap((uint8_t *)KEYBOARD_REPORT_MAP, sizeof(KEYBOARD_REPORT_MAP));
  _hidDevice->startServices();
  _hidDevice->setBatteryLevel(100);

  uint8_t emptyKeyboardReport[8] = {0};
  _keyboardInput->setValue(emptyKeyboardReport, sizeof(emptyKeyboardReport));

  startAdvertising();
}

void BleLock::startAdvertising() {
  BLEAdvertising *advertising = BLEDevice::getAdvertising();
  if (!_advertisingConfigured) {
    advertising->addServiceUUID(_hidDevice->hidService()->getUUID());
    advertising->addServiceUUID(BLE_ADMIN_SERVICE_UUID);
    advertising->setAppearance(HID_KEYBOARD);
    advertising->setScanResponse(true);
    advertising->setMinPreferred(0x06);
    advertising->setMaxPreferred(0x12);
    _advertisingConfigured = true;
  }
  BLEDevice::startAdvertising();
  Serial.println("BLE advertising started.");
}

void BleLock::loadOwner() {
  _ownerAddress = _prefs.getString("owner", "");
  _ownerIrk = _prefs.getString("irk", "");
  _ownerIsSet = _ownerAddress.length() > 0;
  _ownerIrkIsSet = _ownerIrk.length() > 0;
  logLine("Stored owner: address=" + (_ownerIsSet ? _ownerAddress : String("none")) +
          ", irk=" + (_ownerIrkIsSet ? String("yes") : String("no")));
}

void BleLock::finishOwnerSetup() {
  if (_ownerIsSet) {
    logLine("Saved BLE owner: " + _ownerAddress);
    dumpBondList("setup before cleanup");
    learnOwnerFromSingleBond("setup");
    removeNonOwnerBonds();
    dumpBondList("setup after cleanup");
  } else {
    logLine("No BLE owner saved. First connected phone will become owner.");
    dumpBondList("setup no owner");
  }
}

void BleLock::clearOwnerAndBonds() {
  _prefs.remove("owner");
  _prefs.remove("irk");
  _ownerAddress = "";
  _ownerIrk = "";
  _ownerIsSet = false;
  _ownerIrkIsSet = false;
  _ownerAuthenticated = false;
  _relayOffGraceActive = false;
  for (int i = 0; i < MAX_BLE_CONNS; i++) {
    _conns[i].owner = false;
    _conns[i].waitingAuth = false;
  }
  refreshConnectionState();
  _relay.set(false);
  debug.event(DIAG_EVENT_OWNER_CLEAR, 0);

  int count = esp_ble_get_bond_device_num();
  if (count <= 0) {
    Serial.println("Owner cleared. No BLE bonds were stored.");
    return;
  }

  esp_ble_bond_dev_t devices[15];
  int listSize = count > 15 ? 15 : count;
  if (esp_ble_get_bond_device_list(&listSize, devices) == ESP_OK) {
    for (int i = 0; i < listSize; i++) {
      removeBond(devices[i].bd_addr);
    }
  }

  Serial.println("Owner and all BLE bonds cleared.");
}

void BleLock::saveOwnerIdentity(const String &address, const String &irk) {
  _ownerAddress = address;
  _ownerIrk = irk;
  _ownerIsSet = true;
  _ownerIrkIsSet = _ownerIrk.length() > 0;
  _prefs.putString("owner", _ownerAddress);
  _prefs.putString("irk", _ownerIrk);
  logLine("BLE owner saved. address=" + _ownerAddress + ", irk=" + (_ownerIrkIsSet ? "yes" : "no"));
}

bool BleLock::isOwnerAddress(const String &address) const {
  return _ownerIsSet && address.equalsIgnoreCase(_ownerAddress);
}

bool BleLock::isOwnerIdentity(const String &address, const String &irk) const {
  if (_ownerIrkIsSet && irk.length() > 0 && irk.equalsIgnoreCase(_ownerIrk)) {
    return true;
  }
  return isOwnerAddress(address);
}

bool BleLock::learnOwnerFromSingleBond(const String &reason) {
  if (!_ownerIsSet || _ownerIrkIsSet) {
    return _ownerIrkIsSet;
  }

  int count = esp_ble_get_bond_device_num();
  if (count != 1) {
    logLine("Owner IRK not learned (" + reason + "): bond count=" + String(count));
    return false;
  }

  esp_ble_bond_dev_t device;
  int listSize = 1;
  if (esp_ble_get_bond_device_list(&listSize, &device) != ESP_OK || listSize != 1) {
    logLine("Owner IRK not learned (" + reason + "): bond list read failed");
    return false;
  }

  String bondedAddress = addressToString(device.bd_addr);
  String identityAddress = addressToString(device.bond_key.pid_key.static_addr);
  String bondedIrk = bondIrkToString(device);
  bool bondMatchesSavedOwner = isOwnerAddress(bondedAddress) ||
                               isOwnerAddress(identityAddress);
  if (!bondMatchesSavedOwner) {
    for (int i = 0; i < MAX_BLE_CONNS; i++) {
      if (_conns[i].active &&
          isOwnerAddress(addressToString(_conns[i].bda))) {
        bondMatchesSavedOwner = true;
        break;
      }
    }
  }
  if (!bondMatchesSavedOwner) {
    logLine("Owner IRK not learned (" + reason + "): the only bond does not match saved owner");
    return false;
  }

  saveOwnerIdentity(bondedAddress, bondedIrk);
  logLine("Owner updated from the only BLE bond (" + reason + ")");
  return bondedIrk.length() > 0;
}

bool BleLock::saveOwnerFromBondedPeer(const esp_bd_addr_t peerAddress, const String &fallbackAddress,
                                      const String &reason) {
  int count = esp_ble_get_bond_device_num();
  if (count <= 0) {
    logLine("Owner bond not found (" + reason + "): no stored bonds");
    return false;
  }

  esp_ble_bond_dev_t devices[15];
  bool saved = false;
  int listSize = count > 15 ? 15 : count;
  if (esp_ble_get_bond_device_list(&listSize, devices) == ESP_OK) {
    for (int i = 0; i < listSize; i++) {
      bool matchesPeer = addressesEqual(devices[i].bd_addr, peerAddress) ||
                         addressesEqual(devices[i].bond_key.pid_key.static_addr, peerAddress);
      if (matchesPeer || listSize == 1) {
        String bondedAddress = addressToString(devices[i].bd_addr);
        String bondedIrk = bondIrkToString(devices[i]);
        saveOwnerIdentity(bondedAddress.length() > 0 ? bondedAddress : fallbackAddress, bondedIrk);
        logLine("Owner saved from BLE bond (" + reason + ")");
        saved = true;
        break;
      }
    }
  }

  return saved;
}

String BleLock::findPeerIrk(const esp_bd_addr_t peerAddress) {
  int count = esp_ble_get_bond_device_num();
  if (count <= 0) {
    return "";
  }

  esp_ble_bond_dev_t devices[15];
  String irk;
  int listSize = count > 15 ? 15 : count;
  if (esp_ble_get_bond_device_list(&listSize, devices) == ESP_OK) {
    for (int i = 0; i < listSize; i++) {
      if (addressesEqual(devices[i].bd_addr, peerAddress) ||
          addressesEqual(devices[i].bond_key.pid_key.static_addr, peerAddress)) {
        irk = bondIrkToString(devices[i]);
        break;
      }
    }
  }

  return irk;
}

void BleLock::dumpBondList(const String &reason) {
  int count = esp_ble_get_bond_device_num();
  logLine("Bond dump (" + reason + "): count=" + String(count));
  if (count <= 0) {
    return;
  }

  esp_ble_bond_dev_t devices[15];
  int listSize = count > 15 ? 15 : count;
  if (esp_ble_get_bond_device_list(&listSize, devices) == ESP_OK) {
    for (int i = 0; i < listSize; i++) {
      String bondedAddress = addressToString(devices[i].bd_addr);
      String identityAddress = addressToString(devices[i].bond_key.pid_key.static_addr);
      String bondedIrk = bondIrkToString(devices[i]);
      bool isOwnerBond = isOwnerIdentity(bondedAddress, bondedIrk) || isOwnerAddress(identityAddress);
      logLine("  bond[" + String(i) + "] addr=" + bondedAddress +
              " identity=" + identityAddress +
              " keyMask=0x" + String(devices[i].bond_key.key_mask, HEX) +
              " irk=" + (bondedIrk.length() > 0 ? "yes" : "no") +
              " owner=" + (isOwnerBond ? "yes" : "no"));
    }
  } else {
    logLine("Bond dump failed: esp_ble_get_bond_device_list");
  }
}

void BleLock::removeNonOwnerBonds() {
  int count = esp_ble_get_bond_device_num();
  if (count <= 0) {
    return;
  }

  esp_ble_bond_dev_t devices[15];
  int listSize = count > 15 ? 15 : count;
  if (esp_ble_get_bond_device_list(&listSize, devices) == ESP_OK) {
    for (int i = 0; i < listSize; i++) {
      String bondedAddress = addressToString(devices[i].bd_addr);
      String identityAddress = addressToString(devices[i].bond_key.pid_key.static_addr);
      String bondedIrk = bondIrkToString(devices[i]);
      bool isOwnerBond = isOwnerIdentity(bondedAddress, bondedIrk) || isOwnerAddress(identityAddress);
      if (!isOwnerBond) {
        Serial.print("Removing non-owner BLE bond: ");
        Serial.println(bondedAddress);
        removeBond(devices[i].bd_addr);
      }
    }
  }
}

void BleLock::removeBond(const esp_bd_addr_t address) {
  esp_bd_addr_t copy;
  memcpy(copy, address, sizeof(esp_bd_addr_t));
  esp_ble_remove_bond_device(copy);
}

String BleLock::addressToString(const esp_bd_addr_t address) {
  char buffer[18];
  snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X",
           address[0], address[1], address[2], address[3], address[4], address[5]);
  return String(buffer);
}

bool BleLock::addressesEqual(const esp_bd_addr_t left, const esp_bd_addr_t right) {
  return memcmp(left, right, sizeof(esp_bd_addr_t)) == 0;
}

String BleLock::bytesToHexString(const uint8_t *bytes, size_t length) {
  String value;
  value.reserve(length * 2);
  for (size_t i = 0; i < length; i++) {
    char part[3];
    snprintf(part, sizeof(part), "%02X", bytes[i]);
    value += part;
  }
  return value;
}

String BleLock::bondIrkToString(const esp_ble_bond_dev_t &device) {
  if ((device.bond_key.key_mask & ESP_LE_KEY_PID) == 0) {
    return "";
  }

  bool hasNonZeroByte = false;
  for (int i = 0; i < 16; i++) {
    if (device.bond_key.pid_key.irk[i] != 0) {
      hasNonZeroByte = true;
      break;
    }
  }

  if (!hasNonZeroByte) {
    return "";
  }

  return bytesToHexString(device.bond_key.pid_key.irk, 16);
}

void BleLock::stop() { BLEDevice::deinit(true); }
