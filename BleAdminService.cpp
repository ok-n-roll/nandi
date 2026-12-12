#include "BleAdminService.h"
#include "Config.h"
#include "DebugManager.h"
#include "Logger.h"

#include <BLE2902.h>
#include <esp_gatt_defs.h>

namespace {
const uint8_t ADMIN_MSG_TELEMETRY = 0x01;
const uint8_t ADMIN_MSG_RESPONSE = 0x02;
const uint8_t ADMIN_MSG_LOG = 0x03;
const uint8_t ADMIN_MSG_COMMAND = 0x10;

const size_t ADMIN_HEADER = 3;
const size_t ADMIN_MAX_FRAME = 20;
const uint8_t ADMIN_MAX_COMMAND_CHUNKS = 8;

// Cheap JSON string escaping for the few text fields we expose.
String jsonEscape(const String &in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    const char c = in.charAt(i);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else if ((uint8_t)c < 0x20) {
      out += ' ';
    } else {
      out += c;
    }
  }
  return out;
}
} // namespace

BleAdminService::BleAdminService(GPSManager &gps, DHTManager &dht,
                                 RelayController &relay, BleLock &bleLock,
                                 WebServerManager &web)
    : _gps(gps), _dht(dht), _relay(relay), _bleLock(bleLock), _web(web) {}

void BleAdminService::begin(BLEServer *server) {
  _server = server;
  if (_server == nullptr) {
    Serial.println("BLE admin: server is not available.");
    return;
  }

  BLEService *service = _server->createService(BLE_ADMIN_SERVICE_UUID);

  _telemetryChar = service->createCharacteristic(
      BLE_ADMIN_TELEMETRY_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  _telemetryChar->addDescriptor(new BLE2902());

  _commandChar = service->createCharacteristic(
      BLE_ADMIN_COMMAND_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  _commandCallbacks = new CommandCallbacks(*this);
  _commandChar->setCallbacks(_commandCallbacks);

  _responseChar = service->createCharacteristic(
      BLE_ADMIN_RESPONSE_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  _responseChar->addDescriptor(new BLE2902());

  service->start();
  _ready = true;
  Serial.println("BLE admin service ready: FFE0/FFE1/FFE2/FFE3");
}

void BleAdminService::loop() {
  if (!_ready) {
    return;
  }

  const unsigned long now = millis();

  if (_pendingCommand.length() > 0) {
    const uint16_t connId = _pendingConnId;
    String command = _pendingCommand;
    _pendingCommand = "";
    _pendingConnId = 0xFFFF;
    processCommand(connId, command);
  }

  if (_rebootAtMs != 0 && (long)(now - _rebootAtMs) >= 0) {
    _rebootAtMs = 0;
    Serial.println("BLE admin: rebooting.");
    delay(100);
    ESP.restart();
  }

  // One chunk every 15 ms keeps the BLE stack and the phone happy. Web
  // Bluetooth does not expose the MTU, so the default 20-byte frame is used.
  if (_txBuf.length() > 0 && now - _lastTxMs >= 15) {
    _lastTxMs = now;
    sendNextChunk();
  }

  if (now - _lastTelemetryMs >= 1000) {
    _lastTelemetryMs = now;
    // Only send data to an authenticated owner: a random nearby client must
    // not be able to subscribe and read the GPS position or odometer.
    if (_bleLock.isOwnerAuthenticated()) {
      queueMessage(ADMIN_MSG_TELEMETRY, telemetryJson());
    }
  }
}

String BleAdminService::telemetryJson() {
  String out;
  out.reserve(384);
  out += "{\"v\":\"";
  out += FIRMWARE_VERSION;
  out += "\",\"up\":";
  out += String((unsigned long)(debug.uptimeMs() / 1000));
  out += ",\"heap\":";
  out += String((unsigned long)debug.freeHeap());
  out += ",\"minheap\":";
  out += String((unsigned long)debug.minFreeHeap());
  out += ",\"gap\":";
  out += String((unsigned long)debug.maxLoopGapMs());
  out += ",\"rst\":\"";
  out += debug.resetReasonName(debug.resetReason());
  out += "\",\"sp\":";
  out += String(_gps.getSpeedKmph(), 1);
  out += ",\"fix\":";
  out += _gps.isFixed() ? "1" : "0";
  out += ",\"lat\":";
  out += String(_gps.getLat(), 6);
  out += ",\"lon\":";
  out += String(_gps.getLon(), 6);
  out += ",\"odo\":";
  out += String(_gps.getTotalOdometer(), 2);
  out += ",\"day\":";
  out += String(_gps.getDailyOdometer(), 2);
  out += ",\"srv\":";
  out += String(_gps.getServiceOdometer(), 2);
  out += ",\"t\":";
  out += String(_dht.getTemperature(), 1);
  out += ",\"h\":";
  out += String(_dht.getHumidity(), 0);
  out += ",\"dht\":";
  out += _dht.isDataValid() ? "1" : "0";
  out += ",\"relay\":";
  out += _relay.isOn() ? "1" : "0";
  out += ",\"owner\":";
  out += _bleLock.hasOwner() ? "1" : "0";
  out += ",\"auth\":";
  out += _bleLock.isOwnerAuthenticated() ? "1" : "0";
  out += ",\"ap\":";
  out += _web.isApActive() ? "1" : "0";
  out += ",\"sta\":";
  out += _web.isStaConnected() ? "1" : "0";
  out += ",\"ip\":\"";
  out += jsonEscape(_web.staIp());
  out += "\",\"ota\":";
  out += _web.isOtaInProgress() ? String(_web.otaProgress() >= 0
                                             ? String(_web.otaProgress())
                                             : String(0))
                                : String(-1);
  out += ",\"ssid\":\"";
  out += jsonEscape(_web.wifiSsid());
  out += "\"}";
  return out;
}

void BleAdminService::queueMessage(uint8_t type, const String &payload) {
  if (payload.length() == 0) {
    return;
  }

  // A response must not be overwritten by periodic telemetry.
  if (_txBuf.length() > 0 && _txType != ADMIN_MSG_TELEMETRY &&
      type == ADMIN_MSG_TELEMETRY) {
    return;
  }

  String data = payload;
  const size_t maxBytes = 255UL * BLE_ADMIN_CHUNK_PAYLOAD;
  if (data.length() > maxBytes) {
    data = data.substring(0, maxBytes);
  }

  const size_t totalChunks =
      (data.length() + BLE_ADMIN_CHUNK_PAYLOAD - 1) / BLE_ADMIN_CHUNK_PAYLOAD;
  if (totalChunks == 0) {
    return;
  }

  _txType = type;
  _txBuf = data;
  _txOffset = 0;
  _txChunk = 0;
  _txTotal = (uint8_t)totalChunks;
}

void BleAdminService::sendNextChunk() {
  if (_txBuf.length() == 0) {
    return;
  }

  const size_t remaining = _txBuf.length() - _txOffset;
  const size_t chunk = remaining > BLE_ADMIN_CHUNK_PAYLOAD
                           ? BLE_ADMIN_CHUNK_PAYLOAD
                           : remaining;

  uint8_t frame[ADMIN_MAX_FRAME];
  frame[0] = _txType;
  frame[1] = _txChunk;
  frame[2] = _txTotal;
  memcpy(frame + ADMIN_HEADER, _txBuf.c_str() + _txOffset, chunk);

  BLECharacteristic *target =
      _txType == ADMIN_MSG_TELEMETRY ? _telemetryChar : _responseChar;
  if (target != nullptr) {
    target->setValue(frame, chunk + ADMIN_HEADER);
    target->notify();
  }

  _txOffset += chunk;
  _txChunk++;
  if (_txOffset >= _txBuf.length()) {
    _txBuf = "";
    _txOffset = 0;
    _txChunk = 0;
    _txTotal = 0;
  }
}

void BleAdminService::handleCommandChunk(uint16_t connId, const uint8_t *data,
                                         size_t length) {
  if (length < ADMIN_HEADER) {
    return;
  }

  const uint8_t type = data[0];
  const uint8_t index = data[1];
  const uint8_t total = data[2];
  if (type != ADMIN_MSG_COMMAND || total == 0 ||
      total > ADMIN_MAX_COMMAND_CHUNKS || index >= total) {
    return;
  }

  if (index == 0) {
    _cmdConnId = connId;
    _cmdChunk = 0;
    _cmdTotal = total;
    _cmdBuf = "";
    _cmdBuf.reserve(total * BLE_ADMIN_CHUNK_PAYLOAD);
  }

  if (connId != _cmdConnId || index != _cmdChunk) {
    // Interleaved or broken sequence: drop the partial command.
    _cmdBuf = "";
    _cmdChunk = 0;
    _cmdTotal = 0;
    _cmdConnId = 0xFFFF;
    return;
  }

  _cmdBuf += String((const char *)(data + ADMIN_HEADER),
                    length - ADMIN_HEADER);
  _cmdChunk++;

  if (_cmdChunk >= _cmdTotal) {
    _pendingCommand = _cmdBuf;
    _pendingConnId = connId;
    _cmdBuf = "";
    _cmdChunk = 0;
    _cmdTotal = 0;
    _cmdConnId = 0xFFFF;
  }
}

void BleAdminService::processCommand(uint16_t connId, const String &commandRaw) {
  String command = commandRaw;
  command.trim();
  if (command.length() == 0) {
    return;
  }

  if (!_bleLock.isOwnerConnection(connId)) {
    queueResponse("err auth: owner only");
    return;
  }

  Serial.println("BLE admin command: " + command);

  if (command == "status") {
    queueResponse(telemetryJson());
    return;
  }

  // Ignition relay control. Only the authenticated owner can reach this
  // point (checked above). Turning the ignition ON is explicit, so the phone
  // must confirm it in the UI.
  if (command == "relay on" || command == "ignition on") {
    _relay.set(true);
    queueResponse("ok relay on");
    return;
  }

  if (command == "relay off" || command == "ignition off") {
    _relay.set(false);
    queueResponse("ok relay off");
    return;
  }

  if (command == "diag") {
    queueResponse(debug.buildReport());
    return;
  }

  if (command == "reset_daily") {
    _gps.resetDailyOdometer();
    queueResponse("ok daily odometer reset");
    return;
  }

  if (command == "reset_service") {
    _gps.resetServiceOdometer();
    queueResponse("ok service odometer reset");
    return;
  }

  if (command == "clear_owner") {
    _bleLock.clearOwnerAndBonds();
    queueResponse("ok owner cleared, rebooting");
    _rebootAtMs = millis() + 1200;
    return;
  }

  if (command == "reboot") {
    queueResponse("ok rebooting");
    _rebootAtMs = millis() + 800;
    return;
  }

  if (command == "service_mode") {
    if (_relay.isOn()) {
      queueResponse("err ignition on: turn it off first");
      return;
    }
    _web.startServiceMode(SERVICE_MODE_DURATION_MS);
    queueResponse("ok service mode: AP Nandi for " +
                  String(SERVICE_MODE_DURATION_MS / 60000UL) + " min");
    return;
  }

  if (command == "ota_check") {
    if (_relay.isOn()) {
      queueResponse("err ignition on: turn it off first");
      return;
    }
    _web.requestOtaCheck();
    queueResponse("ok checking updates");
    return;
  }

  if (command.startsWith("wifi ")) {
    String args = command.substring(5);
    args.trim();
    const int separator = args.indexOf('|');
    if (separator < 0) {
      queueResponse("err wifi: use 'wifi ssid|password'");
      return;
    }
    String ssid = args.substring(0, separator);
    String pass = args.substring(separator + 1);
    ssid.trim();
    if (ssid.length() == 0) {
      queueResponse("err wifi: empty ssid");
      return;
    }
    if (_web.setWifiCredentials(ssid, pass)) {
      queueResponse("ok wifi saved: " + ssid);
    } else {
      queueResponse("err wifi: save failed");
    }
    return;
  }

  queueResponse("err unknown command");
}

void BleAdminService::CommandCallbacks::onWrite(
    BLECharacteristic *characteristic, esp_ble_gatts_cb_param_t *param) {
  if (param == nullptr) {
    return;
  }
  _service.handleCommandChunk(param->write.conn_id, param->write.value,
                              param->write.len);
}
