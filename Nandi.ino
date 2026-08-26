#include <Arduino.h>

#include "BleLock.h"
#include "Config.h"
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

unsigned long lastDisplayUpdate = 0;

void setup() {
  setCpuFrequencyMhz(80); // Снижаем частоту процессора до 80 МГц для предотвращения нагрева и экономии батареи
  Serial.begin(115200);
  delay(1000); // Даем время для стабилизации питания и очистки буфера Serial
  Serial.println();
  Serial.println();
  Serial.println("======================================");
  Serial.println("      Nandi System Booting...         ");
  Serial.println("======================================");

#if defined(ESP_IDF_VERSION_MAJOR) && ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t twdt_config = {
      .timeout_ms = 8000,
      .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
      .trigger_panic = true,
  };
  esp_task_wdt_reconfigure(&twdt_config);
  esp_task_wdt_add(NULL);
#else
  esp_task_wdt_init(8, true);
  esp_task_wdt_add(NULL);
#endif

  relay.begin();
  bleLock.begin();
  gps.begin();
  dht.begin();
  display.begin();
  webServerManager.begin();
}

void loop() {
  esp_task_wdt_reset();

  webServerManager.loop();
  bleLock.loop();
  gps.loop();
  dht.loop();
  
  bool active = bleLock.isUnlocked();
  display.setPower(active);
  
  if (active && (millis() - lastDisplayUpdate >= 500)) {
    display.update(gps, dht);
    lastDisplayUpdate = millis();
  }

  delay(10); // Снижаем температуру и нагрузку на ядро процессора
}
