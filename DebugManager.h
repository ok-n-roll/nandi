#pragma once

#include <Arduino.h>

// Event codes are stored as one byte in the RTC "black box" ring buffer.
// Keep the values stable: the web report translates them to text.
enum DiagEventCode : uint8_t {
  DIAG_EVENT_NONE = 0,
  DIAG_EVENT_BOOT = 1,
  DIAG_EVENT_STAGE = 2,
  DIAG_EVENT_RELAY = 3,
  DIAG_EVENT_RELAY_GRACE = 4,
  DIAG_EVENT_RELAY_RESTORE = 5,
  DIAG_EVENT_BLE_CONNECT = 6,
  DIAG_EVENT_BLE_DISCONNECT = 7,
  DIAG_EVENT_BLE_AUTH_OK = 8,
  DIAG_EVENT_BLE_AUTH_FAIL = 9,
  DIAG_EVENT_BLE_ADVERTISING = 10,
  DIAG_EVENT_WIFI_AP_ON = 11,
  DIAG_EVENT_WIFI_AP_OFF = 12,
  DIAG_EVENT_WIFI_STA_CONNECT = 13,
  DIAG_EVENT_WIFI_STA_DISCONNECT = 14,
  DIAG_EVENT_WIFI_MDNS = 15,
  DIAG_EVENT_OTA_CHECK = 16,
  DIAG_EVENT_OTA_AVAILABLE = 17,
  DIAG_EVENT_OTA_START = 18,
  DIAG_EVENT_OTA_PROGRESS = 19,
  DIAG_EVENT_OTA_FAIL = 20,
  DIAG_EVENT_OTA_SKIP = 21,
  DIAG_EVENT_WEB_RESET = 22,
  DIAG_EVENT_OWNER_CLEAR = 23,
  DIAG_EVENT_LOOP_STALL = 24,
  DIAG_EVENT_HEAP_LOW = 25,
  DIAG_EVENT_NVS_SAVE = 26,
  DIAG_EVENT_GPS_FIX = 27,
  DIAG_EVENT_MOVING = 28,
};

enum DiagStage : uint8_t {
  DIAG_STAGE_BOOT = 0,
  DIAG_STAGE_SETUP_RELAY = 1,
  DIAG_STAGE_SETUP_BLE = 2,
  DIAG_STAGE_SETUP_GPS = 3,
  DIAG_STAGE_SETUP_DHT = 4,
  DIAG_STAGE_SETUP_DISPLAY = 5,
  DIAG_STAGE_SETUP_WEB = 6,
  DIAG_STAGE_LOOP_WEB = 7,
  DIAG_STAGE_LOOP_BLE = 8,
  DIAG_STAGE_LOOP_GPS = 9,
  DIAG_STAGE_LOOP_DHT = 10,
  DIAG_STAGE_LOOP_DISPLAY = 11,
  DIAG_STAGE_LOOP_SLEEP = 12,
  DIAG_STAGE_OTA = 13,
  DIAG_STAGE_UNKNOWN = 255,
};

struct DiagEvent {
  uint32_t ms;
  uint32_t value;
  uint16_t boot;
  uint8_t code;
  uint8_t flags;
};

struct DiagBootSummary {
  uint32_t bootId;
  uint32_t uptimeMs;
  uint32_t minFreeHeap;
  uint32_t maxLoopGapMs;
  uint32_t resetReason;
  uint32_t rtcResetReason;
  uint8_t stage;
  uint8_t flags;
  uint16_t reserved;
};

class DebugManager {
public:
  void begin();
  void loop();

  // Adds a compact event to the RTC ring buffer. Safe to call from BLE /
  // network callbacks: it only writes to RTC memory under a short critical
  // section and never touches flash or Serial.
  void event(uint8_t code, uint32_t value = 0);
  void setStage(uint8_t stage);
  void setRelay(bool on);

  uint32_t bootId() const { return _bootId; }
  uint32_t resetReason() const { return _resetReason; }
  uint32_t rtcResetReason() const { return _rtcResetReason; }
  uint32_t uptimeMs() const;
  uint32_t freeHeap() const;
  uint32_t minFreeHeap() const;
  uint32_t maxLoopGapMs() const;
  uint32_t previousUptimeMs() const { return _prevUptimeMs; }
  uint32_t previousMinFreeHeap() const { return _prevMinFreeHeap; }
  uint32_t previousMaxLoopGapMs() const { return _prevMaxLoopGapMs; }
  uint8_t previousStage() const { return _prevStage; }

  bool lastRelayWasOn() const { return _lastRelayOn; }
  bool shouldRestoreRelay() const;
  const char *stageName(uint8_t stage) const;
  const char *resetReasonName(uint32_t reason) const;
  const char *eventName(uint8_t code) const;
  const char *rtcResetReasonName(uint32_t reason) const;
  String formatUptime(uint32_t ms) const;
  String buildReport();

private:
  void savePreviousBoot(bool rtcValid);
  void appendEvents(String &out, const char *title, const DiagEvent *events,
                    uint16_t head, uint16_t count) const;
  void appendEventLine(String &out, const DiagEvent &event) const;

  uint32_t _bootId = 0;
  uint32_t _resetReason = 0;
  uint32_t _rtcResetReason = 0;
  uint32_t _prevUptimeMs = 0;
  uint32_t _prevMinFreeHeap = 0;
  uint32_t _prevMaxLoopGapMs = 0;
  uint8_t _prevStage = DIAG_STAGE_UNKNOWN;
  bool _lastRelayOn = false;
  bool _relayStateDirty = false;
  unsigned long _lastStallEventMs = 0;
  unsigned long _lastHeapEventMs = 0;
};

extern DebugManager debug;
