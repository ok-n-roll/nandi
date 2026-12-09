#include "DebugManager.h"

#include <Preferences.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp32/rom/rtc.h>

namespace {

const uint32_t DIAG_RTC_MAGIC = 0x4E444731; // "NDG1"
const uint16_t DIAG_RTC_VERSION = 1;
const uint16_t DIAG_EVENT_COUNT = 48;
const uint16_t DIAG_BOOT_HISTORY = 8;
const uint32_t DIAG_STALL_THRESHOLD_MS = 1500;
const uint32_t DIAG_HEAP_LOW_BYTES = 24000;
const unsigned long DIAG_STALL_EVENT_INTERVAL_MS = 1000;
const unsigned long DIAG_HEAP_EVENT_INTERVAL_MS = 5000;

struct DiagRtcState {
  uint32_t magic;
  uint16_t version;
  uint16_t reserved0;
  uint32_t bootId;
  uint32_t uptimeMs;
  uint32_t minFreeHeap;
  uint32_t maxLoopGapMs;
  uint32_t lastLoopMs;
  uint32_t loopCount;
  uint32_t resetReason;
  uint32_t rtcResetReason;
  uint8_t lastRelayOn;
  uint8_t stage;
  uint8_t reserved1;
  uint8_t reserved2;
  uint16_t head;
  uint16_t count;
  DiagEvent events[DIAG_EVENT_COUNT];
};

struct DiagStore {
  uint32_t magic;
  uint16_t version;
  uint16_t count;
  uint16_t next;
  uint16_t reserved;
  uint32_t lastBootId;
  DiagBootSummary history[DIAG_BOOT_HISTORY];
  uint16_t prevHead;
  uint16_t prevCount;
  DiagEvent prevEvents[DIAG_EVENT_COUNT];
};

const uint32_t DIAG_STORE_MAGIC = 0x4E445331; // "NDS1"
const uint16_t DIAG_STORE_VERSION = 1;

// RTC memory survives software resets, panics and watchdog resets. It is
// intentionally not initialised by the C runtime.
RTC_NOINIT_ATTR DiagRtcState g_rtc;

portMUX_TYPE g_eventMux = portMUX_INITIALIZER_UNLOCKED;
Preferences g_prefs;
DiagStore g_store;

void resetStore() {
  memset(&g_store, 0, sizeof(g_store));
  g_store.magic = DIAG_STORE_MAGIC;
  g_store.version = DIAG_STORE_VERSION;
  g_store.count = 0;
  g_store.next = 0;
  g_store.lastBootId = 0;
  g_store.prevHead = 0;
  g_store.prevCount = 0;
}

} // namespace

DebugManager debug;

void DebugManager::begin() {
  g_prefs.begin("nandi-diag", false);

  resetStore();
  size_t storedLength = g_prefs.getBytesLength("store");
  if (storedLength == sizeof(g_store)) {
    g_prefs.getBytes("store", &g_store, sizeof(g_store));
    if (g_store.magic != DIAG_STORE_MAGIC ||
        g_store.version != DIAG_STORE_VERSION) {
      resetStore();
    }
  }

  const bool rtcValid =
      (g_rtc.magic == DIAG_RTC_MAGIC && g_rtc.version == DIAG_RTC_VERSION);

  if (rtcValid) {
    _prevUptimeMs = g_rtc.uptimeMs;
    _prevMinFreeHeap = g_rtc.minFreeHeap;
    _prevMaxLoopGapMs = g_rtc.maxLoopGapMs;
    _prevStage = g_rtc.stage;
    _lastRelayOn = g_rtc.lastRelayOn != 0;
  } else {
    _prevUptimeMs = 0;
    _prevMinFreeHeap = 0;
    _prevMaxLoopGapMs = 0;
    _prevStage = DIAG_STAGE_UNKNOWN;
    _lastRelayOn = g_prefs.getUChar("relay", 0) != 0;
  }

  _resetReason = (uint32_t)esp_reset_reason();
  _rtcResetReason = (uint32_t)rtc_get_reset_reason(0);

  savePreviousBoot(rtcValid);

  // A power-on means the ignition/power was switched off, so the relay is
  // physically de-energised. Never restore a stale "relay was ON" flag in
  // this case (it would energise the ignition coil on a parked bike).
  if (_resetReason == ESP_RST_POWERON) {
    _lastRelayOn = false;
    g_prefs.putUChar("relay", 0);
  }

  // Start a clean ring for the current boot. The previous boot's events were
  // copied to NVS by savePreviousBoot().
  memset(&g_rtc, 0, sizeof(g_rtc));
  g_rtc.magic = DIAG_RTC_MAGIC;
  g_rtc.version = DIAG_RTC_VERSION;
  g_rtc.bootId = _bootId;
  g_rtc.uptimeMs = 0;
  g_rtc.minFreeHeap = ESP.getFreeHeap();
  g_rtc.maxLoopGapMs = 0;
  g_rtc.lastLoopMs = millis();
  g_rtc.loopCount = 0;
  g_rtc.resetReason = _resetReason;
  g_rtc.rtcResetReason = _rtcResetReason;
  g_rtc.lastRelayOn = _lastRelayOn ? 1 : 0;
  g_rtc.stage = DIAG_STAGE_BOOT;

  event(DIAG_EVENT_BOOT, _resetReason);

  Serial.println();
  Serial.println("---- Nandi black box ----");
  Serial.print(buildReport());
  Serial.println("-------------------------");
  Serial.println();
}

void DebugManager::savePreviousBoot(bool rtcValid) {
  const uint32_t previousBootId =
      rtcValid ? g_rtc.bootId : g_store.lastBootId;
  uint32_t nextBootId = previousBootId + 1;
  if (nextBootId == 0) {
    nextBootId = 1;
  }

  if (rtcValid || g_store.lastBootId != 0) {
    DiagBootSummary &summary = g_store.history[g_store.next];
    memset(&summary, 0, sizeof(summary));
    summary.bootId = previousBootId;
    summary.uptimeMs = rtcValid ? g_rtc.uptimeMs : 0;
    summary.minFreeHeap = rtcValid ? g_rtc.minFreeHeap : 0;
    summary.maxLoopGapMs = rtcValid ? g_rtc.maxLoopGapMs : 0;
    // esp_reset_reason() describes why the current boot started, i.e. why the
    // previous run ended.
    summary.resetReason = _resetReason;
    summary.rtcResetReason = _rtcResetReason;
    summary.stage = rtcValid ? g_rtc.stage : DIAG_STAGE_UNKNOWN;
    summary.flags = rtcValid ? 1 : 0; // 1 = previous run details were available

    g_store.next = (g_store.next + 1) % DIAG_BOOT_HISTORY;
    if (g_store.count < DIAG_BOOT_HISTORY) {
      g_store.count++;
    }
  }

  g_store.lastBootId = nextBootId;

  if (rtcValid) {
    g_store.prevHead = g_rtc.head;
    g_store.prevCount = g_rtc.count;
    memcpy(g_store.prevEvents, g_rtc.events, sizeof(g_store.prevEvents));
  } else {
    g_store.prevHead = 0;
    g_store.prevCount = 0;
  }

  _bootId = nextBootId;
  g_prefs.putBytes("store", &g_store, sizeof(g_store));
  g_prefs.putUChar("relay", _lastRelayOn ? 1 : 0);
}

void DebugManager::loop() {
  if (g_rtc.magic != DIAG_RTC_MAGIC) {
    return;
  }

  const uint32_t now = millis();
  // The first loop() runs after setup, which may legitimately take seconds
  // (display boot screen, BLE/WebServer init). Do not report it as a stall.
  const uint32_t gap =
      g_rtc.loopCount == 0 ? 0 : (uint32_t)(now - g_rtc.lastLoopMs);
  g_rtc.lastLoopMs = now;
  g_rtc.uptimeMs = now;
  g_rtc.loopCount++;

  if (gap > g_rtc.maxLoopGapMs) {
    g_rtc.maxLoopGapMs = gap;
  }
  if (gap > DIAG_STALL_THRESHOLD_MS &&
      now - _lastStallEventMs > DIAG_STALL_EVENT_INTERVAL_MS) {
    _lastStallEventMs = now;
    event(DIAG_EVENT_LOOP_STALL, gap);
  }

  const uint32_t heap = ESP.getFreeHeap();
  if (g_rtc.minFreeHeap == 0 || heap < g_rtc.minFreeHeap) {
    g_rtc.minFreeHeap = heap;
  }
  if (heap < DIAG_HEAP_LOW_BYTES &&
      now - _lastHeapEventMs > DIAG_HEAP_EVENT_INTERVAL_MS) {
    _lastHeapEventMs = now;
    event(DIAG_EVENT_HEAP_LOW, heap);
  }

  if (_relayStateDirty) {
    _relayStateDirty = false;
    g_prefs.putUChar("relay", _lastRelayOn ? 1 : 0);
    event(DIAG_EVENT_NVS_SAVE, _lastRelayOn ? 1 : 0);
  }
}

void DebugManager::event(uint8_t code, uint32_t value) {
  const uint32_t now = millis();
  portENTER_CRITICAL(&g_eventMux);
  if (g_rtc.magic == DIAG_RTC_MAGIC) {
    DiagEvent &entry = g_rtc.events[g_rtc.head];
    entry.ms = now;
    entry.value = value;
    entry.boot = (uint16_t)(g_rtc.bootId & 0xFFFF);
    entry.code = code;
    entry.flags = 0;
    g_rtc.head = (g_rtc.head + 1) % DIAG_EVENT_COUNT;
    if (g_rtc.count < DIAG_EVENT_COUNT) {
      g_rtc.count++;
    }
  }
  portEXIT_CRITICAL(&g_eventMux);
}

void DebugManager::setStage(uint8_t stage) {
  if (g_rtc.magic == DIAG_RTC_MAGIC) {
    g_rtc.stage = stage;
  }
}

void DebugManager::setRelay(bool on) {
  if (_lastRelayOn == on && g_rtc.lastRelayOn == (on ? 1 : 0)) {
    return;
  }
  _lastRelayOn = on;
  _relayStateDirty = true;
  if (g_rtc.magic == DIAG_RTC_MAGIC) {
    g_rtc.lastRelayOn = on ? 1 : 0;
  }
  event(DIAG_EVENT_RELAY, on ? 1 : 0);
}

uint32_t DebugManager::uptimeMs() const {
  return g_rtc.magic == DIAG_RTC_MAGIC ? g_rtc.uptimeMs : 0;
}

uint32_t DebugManager::freeHeap() const { return ESP.getFreeHeap(); }

uint32_t DebugManager::minFreeHeap() const {
  return g_rtc.magic == DIAG_RTC_MAGIC ? g_rtc.minFreeHeap : 0;
}

uint32_t DebugManager::maxLoopGapMs() const {
  return g_rtc.magic == DIAG_RTC_MAGIC ? g_rtc.maxLoopGapMs : 0;
}

bool DebugManager::shouldRestoreRelay() const {
  if (!_lastRelayOn) {
    return false;
  }

  switch (_resetReason) {
  case ESP_RST_PANIC:
  case ESP_RST_INT_WDT:
  case ESP_RST_TASK_WDT:
  case ESP_RST_WDT:
  case ESP_RST_BROWNOUT:
  case ESP_RST_PWR_GLITCH:
  case ESP_RST_CPU_LOCKUP:
    return true;
  default:
    return false;
  }
}

const char *DebugManager::stageName(uint8_t stage) const {
  switch (stage) {
  case DIAG_STAGE_BOOT:
    return "BOOT";
  case DIAG_STAGE_SETUP_RELAY:
    return "SETUP_RELAY";
  case DIAG_STAGE_SETUP_BLE:
    return "SETUP_BLE";
  case DIAG_STAGE_SETUP_GPS:
    return "SETUP_GPS";
  case DIAG_STAGE_SETUP_DHT:
    return "SETUP_DHT";
  case DIAG_STAGE_SETUP_DISPLAY:
    return "SETUP_DISPLAY";
  case DIAG_STAGE_SETUP_WEB:
    return "SETUP_WEB";
  case DIAG_STAGE_LOOP_WEB:
    return "LOOP_WEB";
  case DIAG_STAGE_LOOP_BLE:
    return "LOOP_BLE";
  case DIAG_STAGE_LOOP_GPS:
    return "LOOP_GPS";
  case DIAG_STAGE_LOOP_DHT:
    return "LOOP_DHT";
  case DIAG_STAGE_LOOP_DISPLAY:
    return "LOOP_DISPLAY";
  case DIAG_STAGE_LOOP_SLEEP:
    return "LOOP_SLEEP";
  case DIAG_STAGE_OTA:
    return "OTA";
  default:
    return "UNKNOWN";
  }
}

const char *DebugManager::resetReasonName(uint32_t reason) const {
  switch (reason) {
  case ESP_RST_UNKNOWN:
    return "UNKNOWN";
  case ESP_RST_POWERON:
    return "POWERON";
  case ESP_RST_EXT:
    return "EXT_PIN";
  case ESP_RST_SW:
    return "SW_RESET";
  case ESP_RST_PANIC:
    return "PANIC";
  case ESP_RST_INT_WDT:
    return "INT_WDT";
  case ESP_RST_TASK_WDT:
    return "TASK_WDT";
  case ESP_RST_WDT:
    return "WDT";
  case ESP_RST_DEEPSLEEP:
    return "DEEPSLEEP";
  case ESP_RST_BROWNOUT:
    return "BROWNOUT";
  case ESP_RST_SDIO:
    return "SDIO";
  case ESP_RST_USB:
    return "USB";
  case ESP_RST_JTAG:
    return "JTAG";
  case ESP_RST_EFUSE:
    return "EFUSE";
  case ESP_RST_PWR_GLITCH:
    return "PWR_GLITCH";
  case ESP_RST_CPU_LOCKUP:
    return "CPU_LOCKUP";
  default:
    return "UNKNOWN";
  }
}

const char *DebugManager::rtcResetReasonName(uint32_t reason) const {
  switch (reason) {
  case POWERON_RESET:
    return "POWERON";
  case SW_RESET:
  case SW_CPU_RESET:
    return "SW";
  case OWDT_RESET:
    return "LEGACY_WDT";
  case DEEPSLEEP_RESET:
    return "DEEPSLEEP";
  case SDIO_RESET:
    return "SDIO";
  case TG0WDT_SYS_RESET:
    return "TG0_WDT";
  case TG1WDT_SYS_RESET:
    return "TG1_WDT";
  case RTCWDT_SYS_RESET:
    return "RTC_WDT";
  case TGWDT_CPU_RESET:
    return "TG_WDT_CPU";
  case RTCWDT_CPU_RESET:
    return "RTC_WDT_CPU";
  case EXT_CPU_RESET:
    return "EXT_CPU";
  case RTCWDT_BROWN_OUT_RESET:
    return "BROWNOUT";
  case RTCWDT_RTC_RESET:
    return "RTC_WDT_RTC";
  default:
    return "UNKNOWN";
  }
}

String DebugManager::formatUptime(uint32_t ms) const {
  const uint32_t totalSeconds = ms / 1000;
  const uint32_t days = totalSeconds / 86400;
  const uint32_t hours = (totalSeconds / 3600) % 24;
  const uint32_t minutes = (totalSeconds / 60) % 60;
  const uint32_t seconds = totalSeconds % 60;

  char buffer[32];
  if (days > 0) {
    snprintf(buffer, sizeof(buffer), "%lud %02lu:%02lu:%02lu",
             (unsigned long)days, (unsigned long)hours,
             (unsigned long)minutes, (unsigned long)seconds);
  } else {
    snprintf(buffer, sizeof(buffer), "%02lu:%02lu:%02lu",
             (unsigned long)hours, (unsigned long)minutes,
             (unsigned long)seconds);
  }
  return String(buffer);
}

void DebugManager::appendEvents(String &out, const char *title,
                                const DiagEvent *events, uint16_t head,
                                uint16_t count) const {
  out += title;
  out += "\n";
  if (count == 0) {
    out += "  (нет событий)\n";
    return;
  }

  if (count > DIAG_EVENT_COUNT) {
    count = DIAG_EVENT_COUNT;
  }
  const uint16_t start = (head + DIAG_EVENT_COUNT - count) % DIAG_EVENT_COUNT;
  for (uint16_t i = 0; i < count; i++) {
    const DiagEvent &entry = events[(start + i) % DIAG_EVENT_COUNT];
    appendEventLine(out, entry);
  }
}

void DebugManager::appendEventLine(String &out, const DiagEvent &event) const {
  char value[64];
  switch (event.code) {
  case DIAG_EVENT_BOOT:
    snprintf(value, sizeof(value), "%s", resetReasonName(event.value));
    break;
  case DIAG_EVENT_RELAY:
    snprintf(value, sizeof(value), "%s", event.value ? "ON" : "OFF");
    break;
  case DIAG_EVENT_RELAY_GRACE:
    snprintf(value, sizeof(value), "%s", event.value ? "keep (moving)" : "expired");
    break;
  case DIAG_EVENT_BLE_DISCONNECT:
    snprintf(value, sizeof(value), "%s", event.value ? "relay grace" : "relay off");
    break;
  case DIAG_EVENT_STAGE:
    snprintf(value, sizeof(value), "%s", stageName((uint8_t)event.value));
    break;
  case DIAG_EVENT_OTA_PROGRESS:
    snprintf(value, sizeof(value), "%lu%%", (unsigned long)event.value);
    break;
  case DIAG_EVENT_LOOP_STALL:
    snprintf(value, sizeof(value), "%lu ms", (unsigned long)event.value);
    break;
  case DIAG_EVENT_HEAP_LOW:
    snprintf(value, sizeof(value), "%lu bytes", (unsigned long)event.value);
    break;
  default:
    snprintf(value, sizeof(value), "%lu", (unsigned long)event.value);
    break;
  }

  char line[128];
  snprintf(line, sizeof(line), "  boot %u  t=%lu ms  %s = %s\n",
           (unsigned)event.boot, (unsigned long)event.ms, eventName(event.code),
           value);
  out += line;
}

String DebugManager::buildReport() {
  DiagEvent current[DIAG_EVENT_COUNT];
  uint16_t currentHead = 0;
  uint16_t currentCount = 0;
  if (g_rtc.magic == DIAG_RTC_MAGIC) {
    portENTER_CRITICAL(&g_eventMux);
    memcpy(current, g_rtc.events, sizeof(current));
    currentHead = g_rtc.head;
    currentCount = g_rtc.count;
    portEXIT_CRITICAL(&g_eventMux);
  }

  String out;
  out.reserve(4600);

  char line[160];
  snprintf(line, sizeof(line), "Boot #%lu\n", (unsigned long)_bootId);
  out += line;
  snprintf(line, sizeof(line), "Reset reason : %s (%lu), RTC: %s (%lu)\n",
           resetReasonName(_resetReason), (unsigned long)_resetReason,
           rtcResetReasonName(_rtcResetReason),
           (unsigned long)_rtcResetReason);
  out += line;

  const char *diagnosis = "no obvious firmware cause";
  switch (_resetReason) {
  case ESP_RST_POWERON:
    diagnosis = "normal power-on / power was removed";
    break;
  case ESP_RST_SW:
    diagnosis = "intentional software restart (OTA/reset command)";
    break;
  case ESP_RST_PANIC:
    diagnosis = "firmware exception; download /coredump and decode it";
    break;
  case ESP_RST_TASK_WDT:
  case ESP_RST_INT_WDT:
  case ESP_RST_WDT:
    diagnosis = "watchdog: a task blocked too long (see max loop gap/stage)";
    break;
  case ESP_RST_BROWNOUT:
  case ESP_RST_PWR_GLITCH:
    diagnosis = "power problem: check 5V/3.3V, relay coil, add capacitors";
    break;
  case ESP_RST_CPU_LOCKUP:
    diagnosis = "CPU lockup (double exception); download /coredump";
    break;
  default:
    break;
  }
  snprintf(line, sizeof(line), "Diagnosis    : %s\n", diagnosis);
  out += line;

  snprintf(line, sizeof(line), "Uptime       : %s\n",
           formatUptime(uptimeMs()).c_str());
  out += line;
  snprintf(line, sizeof(line), "Free heap    : %lu (min %lu)\n",
           (unsigned long)freeHeap(), (unsigned long)minFreeHeap());
  out += line;
  snprintf(line, sizeof(line), "Max loop gap : %lu ms\n",
           (unsigned long)maxLoopGapMs());
  out += line;
  snprintf(line, sizeof(line), "Current stage: %s\n",
           stageName(g_rtc.magic == DIAG_RTC_MAGIC ? g_rtc.stage
                                                   : DIAG_STAGE_UNKNOWN));
  out += line;
  snprintf(line, sizeof(line), "Relay state  : %s (restore after reset: %s)\n",
           _lastRelayOn ? "ON" : "OFF",
           shouldRestoreRelay() ? "yes" : "no");
  out += line;

  snprintf(line, sizeof(line), "\nPrevious run : uptime %s, heap min %lu, "
                               "max gap %lu ms, stage %s\n",
           formatUptime(_prevUptimeMs).c_str(),
           (unsigned long)_prevMinFreeHeap,
           (unsigned long)_prevMaxLoopGapMs, stageName(_prevStage));
  out += line;

  out += "\nBoot history (newest last):\n";
  if (g_store.count == 0) {
    out += "  (нет данных)\n";
  } else {
    const uint16_t first =
        (g_store.next + DIAG_BOOT_HISTORY - g_store.count) % DIAG_BOOT_HISTORY;
    for (uint16_t i = 0; i < g_store.count; i++) {
      const DiagBootSummary &s =
          g_store.history[(first + i) % DIAG_BOOT_HISTORY];
      snprintf(line, sizeof(line),
               "  #%lu  reset=%-10s up=%-12s heap_min=%lu gap=%lu ms stage=%s%s\n",
               (unsigned long)s.bootId, resetReasonName(s.resetReason),
               formatUptime(s.uptimeMs).c_str(),
               (unsigned long)s.minFreeHeap, (unsigned long)s.maxLoopGapMs,
               stageName(s.stage), (s.flags & 1) ? "" : " (cold boot)");
      out += line;
    }
  }

  out += "\n";
  appendEvents(out, "Events of previous run:", g_store.prevEvents,
               g_store.prevHead, g_store.prevCount);
  out += "\n";
  appendEvents(out, "Events of current run:", current, currentHead,
               currentCount);
  return out;
}

const char *DebugManager::eventName(uint8_t code) const {
  switch (code) {
  case DIAG_EVENT_BOOT:
    return "BOOT";
  case DIAG_EVENT_STAGE:
    return "STAGE";
  case DIAG_EVENT_RELAY:
    return "RELAY";
  case DIAG_EVENT_RELAY_GRACE:
    return "RELAY_GRACE";
  case DIAG_EVENT_RELAY_RESTORE:
    return "RELAY_RESTORE";
  case DIAG_EVENT_BLE_CONNECT:
    return "BLE_CONNECT";
  case DIAG_EVENT_BLE_DISCONNECT:
    return "BLE_DISCONNECT";
  case DIAG_EVENT_BLE_AUTH_OK:
    return "BLE_AUTH_OK";
  case DIAG_EVENT_BLE_AUTH_FAIL:
    return "BLE_AUTH_FAIL";
  case DIAG_EVENT_BLE_ADVERTISING:
    return "BLE_ADV";
  case DIAG_EVENT_WIFI_AP_ON:
    return "WIFI_AP_ON";
  case DIAG_EVENT_WIFI_AP_OFF:
    return "WIFI_AP_OFF";
  case DIAG_EVENT_WIFI_STA_CONNECT:
    return "WIFI_STA_CONNECT";
  case DIAG_EVENT_WIFI_STA_DISCONNECT:
    return "WIFI_STA_DISCONNECT";
  case DIAG_EVENT_WIFI_MDNS:
    return "WIFI_MDNS";
  case DIAG_EVENT_OTA_CHECK:
    return "OTA_CHECK";
  case DIAG_EVENT_OTA_AVAILABLE:
    return "OTA_AVAILABLE";
  case DIAG_EVENT_OTA_START:
    return "OTA_START";
  case DIAG_EVENT_OTA_PROGRESS:
    return "OTA_PROGRESS";
  case DIAG_EVENT_OTA_FAIL:
    return "OTA_FAIL";
  case DIAG_EVENT_OTA_SKIP:
    return "OTA_SKIP";
  case DIAG_EVENT_WEB_RESET:
    return "WEB_RESET";
  case DIAG_EVENT_OWNER_CLEAR:
    return "OWNER_CLEAR";
  case DIAG_EVENT_LOOP_STALL:
    return "LOOP_STALL";
  case DIAG_EVENT_HEAP_LOW:
    return "HEAP_LOW";
  case DIAG_EVENT_NVS_SAVE:
    return "NVS_SAVE";
  case DIAG_EVENT_GPS_FIX:
    return "GPS_FIX";
  case DIAG_EVENT_MOVING:
    return "MOVING";
  default:
    return "EVENT";
  }
}
