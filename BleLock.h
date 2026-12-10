#pragma once
#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include <BLEHIDDevice.h>
#include <BLEAdvertising.h>
#include <Preferences.h>
#include "RelayController.h"

class BleLock {
public:
    BleLock(const char *deviceName, int clearOwnerPin, uint32_t ownerResetVersion, RelayController &relay);
    void begin();
    void loop();
    void stop(); 
    void clearOwnerAndBonds();
    void enableRecoveryGrace(const char *reason);
    void setMoving(bool moving);

    bool isOwnerAuthenticated() const { return _ownerAuthenticated; }
    bool isConnected() const { return _bleConnected; }
    bool isUnlocked() const { return _bleConnected && _ownerAuthenticated; }
    bool hasOwner() const { return _ownerIsSet; }
    bool ownerIrkIsSet() const { return _ownerIrkIsSet; }

    BLEServer *server() const { return _bleServer; }
    bool isOwnerConnection(uint16_t connId) const;
    bool isOwnerConnection(const uint8_t *bda) const;

    // Make friends with Callbacks so they can access private members
    friend class RelayServerCallbacks;
    friend class RelaySecurityCallbacks;

private:
    static const int MAX_BLE_CONNS = 3;

    struct BleConn {
        bool active = false;
        bool owner = false;
        bool pendingDisconnect = false;
        bool waitingAuth = false;
        bool firstOwner = false;
        uint16_t connId = 0xFFFF;
        uint8_t bda[6] = {0, 0, 0, 0, 0, 0};
        unsigned long authStartedMs = 0;
    };

    BleConn *findConn(uint16_t connId);
    const BleConn *findConn(uint16_t connId) const;
    BleConn *findConn(const uint8_t *bda);
    BleConn *addConn(uint16_t connId, const uint8_t *bda);
    void removeConn(uint16_t connId);
    void refreshConnectionState();

    void setupBle();
    void startAdvertising();
    void loadOwner();
    void finishOwnerSetup();
    void removeNonOwnerBonds();
    void removeBond(const esp_bd_addr_t address);
    static String addressToString(const esp_bd_addr_t address);
    static bool addressesEqual(const esp_bd_addr_t left, const esp_bd_addr_t right);
    static String bytesToHexString(const uint8_t *bytes, size_t length);
    static String bondIrkToString(const esp_ble_bond_dev_t &device);
    
    // Existing members
    bool isOwnerAddress(const String &address) const;
    bool isOwnerIdentity(const String &address, const String &irk) const;
    bool learnOwnerFromSingleBond(const String &reason);
    bool saveOwnerFromBondedPeer(const esp_bd_addr_t peerAddress, const String &fallbackAddress, const String &reason);
    String findPeerIrk(const esp_bd_addr_t peerAddress);
    void dumpBondList(const String &reason);
    void saveOwnerIdentity(const String &address, const String &irk);

    const char *_deviceName;
    int _clearOwnerPin;
    uint32_t _ownerResetVersion;
    RelayController &_relay;
    Preferences _prefs;
    BLEServer *_bleServer = nullptr;
    BLEHIDDevice *_hidDevice = nullptr;
    BLECharacteristic *_keyboardInput = nullptr;
    
    bool _advertisingConfigured = false;
    bool _restartAdvertising = false;
    bool _bleConnected = false;
    bool _ownerIsSet = false;
    bool _ownerIrkIsSet = false;
    bool _ownerAuthenticated = false;
    bool _relayOffGraceActive = false;
    bool _relayGraceKeepLogged = false;
    bool _moving = false;
    BleConn _conns[MAX_BLE_CONNS];
    unsigned long _relayOffAtMs = 0;
    String _ownerAddress;
    String _ownerIrk;
};
