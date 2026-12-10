#pragma once

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLECharacteristic.h>

#include "BleLock.h"
#include "GPSManager.h"
#include "DHTManager.h"
#include "RelayController.h"
#include "WebServerManager.h"

// BLE administration channel used by the Web Bluetooth page (Bluefy/Chrome).
//
// The page talks to one GATT service next to the HID service:
//   FFE1 telemetry  notify, framed chunks with a JSON snapshot
//   FFE2 command    write,  framed chunks with a text command
//   FFE3 response   notify, framed chunks with a text answer
//
// Frame layout (max 20 bytes so it fits the default ATT MTU):
//   byte 0: message type (0x01 telemetry, 0x02 response, 0x03 log,
//                         0x10 command from the client)
//   byte 1: chunk index (0-based)
//   byte 2: total chunk count
//   byte 3..19: 17 payload bytes
class BleAdminService {
public:
  BleAdminService(GPSManager &gps, DHTManager &dht, RelayController &relay,
                  BleLock &bleLock, WebServerManager &web);

  void begin(BLEServer *server);
  void loop();

  bool isReady() const { return _ready; }

private:
  class CommandCallbacks : public BLECharacteristicCallbacks {
    BleAdminService &_service;

  public:
    explicit CommandCallbacks(BleAdminService &service) : _service(service) {}
    void onWrite(BLECharacteristic *characteristic,
                 esp_ble_gatts_cb_param_t *param) override;
  };

  void buildTelemetry(String &out);
  String telemetryJson();
  void queueMessage(uint8_t type, const String &payload);
  void queueResponse(const String &payload) { queueMessage(0x02, payload); }
  void sendNextChunk();
  void handleCommandChunk(uint16_t connId, const uint8_t *data, size_t length);
  void processCommand(uint16_t connId, const String &command);
  void sendWifiResult(uint16_t connId, const String &command);

  GPSManager &_gps;
  DHTManager &_dht;
  RelayController &_relay;
  BleLock &_bleLock;
  WebServerManager &_web;

  BLEServer *_server = nullptr;
  BLECharacteristic *_telemetryChar = nullptr;
  BLECharacteristic *_commandChar = nullptr;
  BLECharacteristic *_responseChar = nullptr;
  CommandCallbacks *_commandCallbacks = nullptr;

  bool _ready = false;

  // Outgoing message queue. Only one message is transmitted at a time; a
  // response always wins over a periodic telemetry snapshot.
  uint8_t _txType = 0;
  uint8_t _txChunk = 0;
  uint8_t _txTotal = 0;
  size_t _txOffset = 0;
  String _txBuf;
  unsigned long _lastTxMs = 0;

  // Incoming command assembly. The Bluetooth stack calls onWrite() from its
  // own task, so the assembled command is handed to loop() and executed in
  // the main loop where NVS, Wi-Fi and BLE server calls are safe.
  uint16_t _cmdConnId = 0xFFFF;
  uint8_t _cmdChunk = 0;
  uint8_t _cmdTotal = 0;
  String _cmdBuf;
  String _pendingCommand;
  uint16_t _pendingConnId = 0xFFFF;

  unsigned long _lastTelemetryMs = 0;
  unsigned long _rebootAtMs = 0;
};
