#include <Arduino.h>

#include "BleLock.h"
#include "BleAdminService.h"
#include "Config.h"
#include "DebugManager.h"
#include "RelayController.h"
#include "Logger.h"
#include "WebServerManager.h" // New file
#include "GPSManager.h"
#include "DHTManager.h"
#include "DisplayManager.h"

#include <esp_task_wdt.h>

DisplayManager display(DISPLAY_SCL_PIN, DISPLAY_SDA_PIN);
RelayController relay(RELAY_PIN, RELAY_ACTIVE_LEVEL);
BleLock bleLock(BLE_DEVICE_NAME, CLEAR_OWNER_PIN, OWNER_RESET_VERSION, relay);
GPSManager gps(GPS_RX_PIN, GPS_TX_PIN);
DHTManager dht(DHT_PIN);
WebServerManager webServerManager(relay, bleLock, gps, dht, display);
BleAdminService bleAdmin(gps, dht, relay, bleLock, webServerManager);

unsigned long lastDisplayUpdate = 0;

void configureWatchdog() {
#if defined(ESP_IDF_VERSION_MAJOR) && ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t twdt_config = {
      .timeout_ms = WDT_TIMEOUT_MS,
      .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
      .trigger_panic = WDT_TRIGGER_PANIC,
  };
  esp_task_wdt_reconfigure(&twdt_config);
  esp_task_wdt_add(NULL);
#else
  esp_task_wdt_init(WDT_TIMEOUT_MS / 1000, WDT_TRIGGER_PANIC);
  esp_task_wdt_add(NULL);
#endif
}

void showBootDiagnostics() {
  char title[32];
  char line1[32];
  char line2[32];
  char line3[32];
  char line4[32];

  snprintf(title, sizeof(title), "BOOT #%lu %s",
           (unsigned long)debug.bootId(),
           debug.resetReasonName(debug.resetReason()));
  snprintf(line1, sizeof(line1), "prev up %s",
           debug.formatUptime(debug.previousUptimeMs()).c_str());
  snprintf(line2, sizeof(line2), "heap %luk min %luk",
           (unsigned long)(debug.freeHeap() / 1024),
           (unsigned long)(debug.minFreeHeap() / 1024));
  snprintf(line3, sizeof(line3), "gap %lums",
           (unsigned long)debug.previousMaxLoopGapMs());
  snprintf(line4, sizeof(line4), "stage %.12s",
           debug.stageName(debug.previousStage()));

  display.showBootInfo(title, line1, line2, line3, line4);
  delay(4000);
}

void setup() {
  setCpuFrequencyMhz(80); // Снижаем частоту процессора до 80 МГц для предотвращения нагрева и экономии батареи
  Serial.begin(115200);
  delay(1000); // Даем время для стабилизации питания и очистки буфера Serial
  Serial.println();
  Serial.println();
  Serial.println("======================================");
  Serial.println("      Nandi System Booting...         ");
  Serial.println("======================================");

  debug.begin();
  configureWatchdog();

  // If the MCU reset unexpectedly while ignition was ON, re-energise the
  // relay immediately. This keeps the engine running during a short MCU
  // reboot and gives the phone time to reconnect.
  const bool restoreRelay = debug.shouldRestoreRelay();

  debug.setStage(DIAG_STAGE_SETUP_RELAY);
  relay.begin();
  // Keep the persisted relay state in sync with the real pin state. This also
  // clears a stale "was ON" flag after a power-on reset.
  debug.setRelay(relay.isOn());

  if (restoreRelay) {
    debug.event(DIAG_EVENT_RELAY_RESTORE, debug.resetReason());
    relay.set(true);
  }

  debug.setStage(DIAG_STAGE_SETUP_BLE);
  bleLock.begin();
  bleAdmin.begin(bleLock.server());
  if (restoreRelay) {
    bleLock.enableRecoveryGrace("unexpected reset");
  }

  debug.setStage(DIAG_STAGE_SETUP_GPS);
  gps.begin();
  debug.setStage(DIAG_STAGE_SETUP_DHT);
  dht.begin();
  debug.setStage(DIAG_STAGE_SETUP_DISPLAY);
  display.begin();
  showBootDiagnostics();
  debug.setStage(DIAG_STAGE_SETUP_WEB);
  webServerManager.begin();

  debug.setStage(DIAG_STAGE_LOOP_SLEEP);
}

void loop() {
  esp_task_wdt_reset();
  debug.loop();

  debug.setStage(DIAG_STAGE_LOOP_WEB);
  webServerManager.loop();

  debug.setStage(DIAG_STAGE_LOOP_BLE);
  bleLock.loop();
  bleAdmin.loop();

  debug.setStage(DIAG_STAGE_LOOP_GPS);
  gps.loop();

  const bool gpsFixed = gps.isFixed();
  bleLock.setMoving(gpsFixed && gps.getSpeedKmph() > 3.0f);

  debug.setStage(DIAG_STAGE_LOOP_DHT);
  dht.loop();

  debug.setStage(DIAG_STAGE_LOOP_DISPLAY);
  bool active = bleLock.isUnlocked();
  display.setPower(active);

  if (active && (millis() - lastDisplayUpdate >= 500)) {
    display.update(gps, dht);
    lastDisplayUpdate = millis();
  }

  debug.setStage(DIAG_STAGE_LOOP_SLEEP);
  delay(10); // Снижаем температуру и нагрузку на ядро процессора
}
