#include "WebServerManager.h"
#include "DebugManager.h"
#include <HTTPUpdate.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_core_dump.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>

WebServerManager::WebServerManager(RelayController &relay, BleLock &bleLock,
                                   GPSManager &gps, DHTManager &dht, DisplayManager &display)
    : _relay(relay), _bleLock(bleLock), _gps(gps), _dht(dht), _display(display), _server(80) {}

bool WebServerManager::setWifiCredentials(const String &ssid, const String &pass) {
  String cleanSsid = ssid;
  cleanSsid.trim();
  if (cleanSsid.length() == 0) {
    return false;
  }

  _wifiSsid = cleanSsid;
  _wifiPass = pass;

  Preferences otaPrefs;
  if (!otaPrefs.begin("ota-settings", false)) {
    return false;
  }
  otaPrefs.putString("ssid", _wifiSsid);
  otaPrefs.putString("pass", _wifiPass);
  otaPrefs.end();
  return true;
}

String WebServerManager::staIp() const {
  if (WiFi.status() == WL_CONNECTED) {
    return WiFi.localIP().toString();
  }
  return String("");
}

void WebServerManager::startServiceMode(unsigned long durationMs) {
  // BLE is the primary channel. Bring the Wi-Fi driver up only here, on an
  // explicit request, never during boot.
  WiFi.mode(WIFI_AP_STA);
  if (!_apActive) {
    WiFi.softAP("Nandi", "oprst8090");
    _apActive = true;
    debug.event(DIAG_EVENT_WIFI_AP_ON, 2);
  }
  startWebServer();
  _wifiActive = true;
  _lastActivityMs = millis();
  _serviceModeUntil = millis() + durationMs;
  Serial.println("Service mode enabled from BLE admin. AP stays up for " +
                 String(durationMs / 60000UL) + " min.");
}

void WebServerManager::startWebServer() {
  if (_webStarted) {
    return;
  }
  // NetworkServer::begin() opens a lwIP socket, so it must only be called
  // after the Wi-Fi/TCP-IP stack has been initialised (AP or STA up).
  ElegantOTA.begin(&_server);
  _server.begin();
  _webStarted = true;
  Serial.println("Web server started.");
}

void WebServerManager::requestOtaCheck() { _triggerOtaCheck = true; }

void WebServerManager::begin() {
  // Load saved OTA & WiFi settings
  Preferences otaPrefs;
  otaPrefs.begin("ota-settings", true);
  _wifiSsid = otaPrefs.getString("ssid", "");
  _wifiPass = otaPrefs.getString("pass", "");
  _firmwareUrl = otaPrefs.getString("url", "");
  otaPrefs.end();

  if (_firmwareUrl.length() == 0) {
    _firmwareUrl = "https://raw.githubusercontent.com/ok-n-roll/nandi/main/build/Nandi.ino.bin";
  }

  // Wi-Fi is now an on-demand service channel only. Starting the SoftAP at
  // boot while the BLE stack is already up crashed the radio
  // (LoadProhibited in ieee80211_hostap_attach / wifi_softap_start) and burned
  // battery. The AP/web server is brought up only by startServiceMode() or by
  // an explicit OTA request, and the BLE link stays the primary channel.
  _apActive = false;
  _wifiActive = false;
  _staConnected = false;
  _lastActivityMs = millis();

  if (_wifiSsid.length() > 0) {
    Serial.print("Saved WiFi STA credentials for OTA: ");
    Serial.println(_wifiSsid);
    // Do not keep a background STA connection while BLE is active. On some
    // ESP32 revisions a STA disconnect during BLE operation resets the chip.
    // The STA link is brought up only for an update check/update, while the
    // ignition relay is OFF.
  }

  _server.on("/", HTTP_GET, [this]() {
    _lastActivityMs = millis();
    String html = "<!DOCTYPE html><html><head><meta charset='UTF-8'><meta "
                  "name='viewport' content='width=device-width, "
                  "initial-scale=1.0'><title>Nandi</title>";
    html += "<style>body{font-family:sans-serif;background:#121212;color:#fff;"
            "padding:15px;} "
            ".card{background:#1e1e1e;padding:15px;border-radius:10px;margin-"
            "bottom:10px;} h2{color:#ff9800;margin:0 0 10px 0;} "
            "input{width:100%;padding:8px;margin:5px "
            "0;background:#333;color:#fff;border:none;border-radius:5px;} "
            "button{width:100%;padding:10px;margin:5px "
            "0;border:none;border-radius:5px;font-weight:bold;} "
            ".btn-blue{background:#2196f3;color:#fff;} "
            ".btn-red{background:#f44336;color:#fff;}</style></head><body>";
    html += "<h1>Nandi 0.2</h1>";

    // Status
    html += "<div class='card'><h2>Status</h2>";
    if (_dht.isDataValid()) {
      html += "<p>Temp: " + String(_dht.getTemperature(), 1) +
              "°C | Hum: " + String(_dht.getHumidity(), 1) + "%</p>";
    } else {
      html += "<p>Temp/Hum: Reading...</p>";
    }
    html += "<p>Daily: " + String(_gps.getDailyOdometer(), 1) + " km</p>";

    html +=
        "<p>Общий пробег: " + String(_gps.getTotalOdometer(), 1) + " km</p>";
    if (_gps.isFixed()) {
      html += "<p><a href='https://www.google.com/maps/search/?api=1&query=" +
              String(_gps.getLat(), 6) + "," + String(_gps.getLon(), 6) +
              "' target='_blank'>View on Map</a></p>";
    }
    html += "</div>";

    // Diagnostics / black box
    html += "<div class='card'><h2>Диагностика</h2>";
    html += "<p>Boot #" + String(debug.bootId()) + " | uptime " +
            debug.formatUptime(debug.uptimeMs()) + "</p>";
    html += "<p>Причина запуска: <b>" +
            String(debug.resetReasonName(debug.resetReason())) + "</b></p>";
    html += "<p>Прошлый запуск: " +
            debug.formatUptime(debug.previousUptimeMs()) + ", stage: " +
            String(debug.stageName(debug.previousStage())) + "</p>";
    html += "<p>Heap: " + String(debug.freeHeap() / 1024) + "K (min " +
            String(debug.minFreeHeap() / 1024) + "K), max loop gap: " +
            String(debug.maxLoopGapMs()) + " ms</p>";
    html += "<p><a href='/diag'>Подробный отчёт</a> | "
            "<a href='/coredump'>Скачать coredump</a></p>";
    html += "</div>";

    html += "<div class='card'>";
    html +=
        "<p>Суточный пробег: " + String(_gps.getDailyOdometer(), 1) + " км</p>";
    html += "<form action='/reset-daily' method='POST'><button type='submit' "
            "class='btn-blue' style='margin-bottom: 10px;'>Сбросить суточный "
            "пробег</button></form>";
    html += "<p>Сервисный пробег: " + String(_gps.getServiceOdometer(), 1) +
            " км</p>";
    html += "<p><small>Для Yamaha FZ рекомендуется каждые 2000 - 3000 "
            "км</small></p>";
    html += "<form action='/reset-service' method='POST'><button type='submit' "
            "class='btn-blue' style='margin-bottom: 10px;'>Сбросить сервисный "
            "пробег</button></form>";
    html += "</div>";

    // Cloud OTA Update Card
    html += "<div class='card'><h2>Обновление прошивки</h2>";
    html += "<p><small>Обновление перезагружает плату и отключает реле. "
            "Перед обновлением выключите зажигание.</small></p>";
    html += "<form action='/save-ota' method='POST'>";
    html += "WiFi SSID:<input name='ssid' value='" + _wifiSsid + "'>";
    html += "WiFi Пароль:<input type='password' name='pass' value='" +
            _wifiPass + "'>";
    html +=
        "Firmware URL (.bin):<input name='url' value='" + _firmwareUrl + "'>";
    html += "<button type='submit' class='btn-blue'>Сохранить WiFi и "
            "URL</button></form>";
    html += "<form action='/start-cloud-update' method='POST'><button "
            "type='submit'>Начать обновление</button></form>";
    html += "</div>";

    html += "<div class='card'>";
    html += "<form action='/reset' method='POST'><button type='submit' "
            "class='btn-red'>Сбросить владельца</button></form>";
    html += "</div>";

    html += "</body></html>";
    _server.send(200, "text/html", html);
  });

  _server.on("/save-ota", HTTP_POST, [this]() {
    _wifiSsid = _server.arg("ssid");
    _wifiPass = _server.arg("pass");
    _firmwareUrl = _server.arg("url");

    Preferences otaPrefs;
    otaPrefs.begin("ota-settings", false);
    otaPrefs.putString("ssid", _wifiSsid);
    otaPrefs.putString("pass", _wifiPass);
    otaPrefs.putString("url", _firmwareUrl);
    otaPrefs.end();

    _server.sendHeader("Location", "/");
    _server.send(303);
  });

  _server.on("/start-cloud-update", HTTP_POST, [this]() {
    String html = "<!DOCTYPE html><html><head>";
    html += "<meta charset='UTF-8'><meta name='viewport' "
            "content='width=device-width, initial-scale=1.0'>";
    html += "<title>Обновление...</title>";
    html += "<style>body { font-family: sans-serif; background: #121212; "
            "color: #fff; padding: 20px; text-align: center; }</style>";
    html += "<script>setTimeout(() => location.href='/update-status', "
            "2000);</script>";
    html += "</head><body><h2>Обновление</h2><p>Подождите...</p></body></html>";
    _server.send(200, "text/html", html);
    _triggerCloudUpdate = true;
  });

  _server.on("/update-status", HTTP_GET, [this]() {
    String html = "<!DOCTYPE html><html><head>";
    html += "<meta charset='UTF-8'><meta name='viewport' "
            "content='width=device-width, initial-scale=1.0'>";
    html += "<title>Status</title>";
    html += "<style>body { font-family: sans-serif; background: #121212; "
            "color: #fff; padding: 20px; }</style>";
    html += "</head><body><h2>Update in progress</h2>";
    html += "<p>Check device logs or wait for reboot.</p>";
    html += "<a href='/'>Back to Home</a></body></html>";
    _server.send(200, "text/html", html);
  });

  _server.on("/reset", HTTP_POST, [this]() {
    debug.event(DIAG_EVENT_WEB_RESET, 0);
    _bleLock.clearOwnerAndBonds();

    String html = "<!DOCTYPE html><html><head><meta charset='UTF-8'><meta "
                  "name='viewport' content='width=device-width, "
                  "initial-scale=1.0'><title>Reset</title>";
    html += "<style>body{font-family:sans-serif;background:#121212;color:#fff;"
            "padding:20px;text-align:center;} "
            ".card{background:#1e1e1e;padding:15px;border-radius:10px;}</"
            "style></head><body>";
    html += "<div class='card'><h2>Успешно</h2><p>Все данные сброшены.</p>";
    html += "<p>Теперь нужно подключить телефон по Bluetooth. <b>Только первый "
            "подключившийся телефон станет владельцем!</b></p>";
    html += "<p><a href='/'>Назад</a></p></div></body></html>";
    _server.send(200, "text/html", html);

    delay(1000);
    ESP.restart();
  });

  _server.on("/reset-daily", HTTP_POST, [this]() {
    _gps.resetDailyOdometer();
    _server.sendHeader("Location", "/");
    _server.send(303);
  });

  _server.on("/reset-service", HTTP_POST, [this]() {
    _gps.resetServiceOdometer();
    _server.sendHeader("Location", "/");
    _server.send(303);
  });

  _server.on("/diag", HTTP_GET, [this]() {
    String report = debug.buildReport();

    char panicReason[200];
    if (esp_core_dump_get_panic_reason(panicReason, sizeof(panicReason)) ==
        ESP_OK) {
      report += "\nPanic reason: ";
      report += panicReason;
      report += "\n";
    }

    esp_core_dump_summary_t summary;
    if (esp_core_dump_get_summary(&summary) == ESP_OK) {
      char task[17];
      memset(task, 0, sizeof(task));
      memcpy(task, summary.exc_task, sizeof(summary.exc_task));
      char line[160];
      snprintf(line, sizeof(line),
               "Crash task: %s, PC=0x%08lx, cause=0x%lx, vaddr=0x%lx\n",
               task, (unsigned long)summary.exc_pc,
               (unsigned long)summary.ex_info.exc_cause,
               (unsigned long)summary.ex_info.exc_vaddr);
      report += line;
      snprintf(line, sizeof(line), "Backtrace (%lu entries%s):\n",
               (unsigned long)summary.exc_bt_info.depth,
               summary.exc_bt_info.corrupted ? ", corrupted" : "");
      report += line;
      const uint32_t depth =
          summary.exc_bt_info.depth > 16 ? 16 : summary.exc_bt_info.depth;
      for (uint32_t i = 0; i < depth; i++) {
        snprintf(line, sizeof(line), "  #%lu 0x%08lx\n", (unsigned long)i,
                 (unsigned long)summary.exc_bt_info.bt[i]);
        report += line;
      }
    }

    _server.send(200, "text/plain; charset=utf-8", report);
  });

  _server.on("/coredump", HTTP_GET, [this]() {
    size_t address = 0;
    size_t size = 0;
    if (esp_core_dump_image_get(&address, &size) != ESP_OK || size == 0) {
      _server.send(404, "text/plain; charset=utf-8", "No coredump stored");
      return;
    }

    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL);
    if (partition == nullptr || address < partition->address ||
        (address - partition->address) + size > partition->size) {
      _server.send(500, "text/plain; charset=utf-8",
                   "Coredump partition not found");
      return;
    }

    const size_t offset = address - partition->address;
    _server.sendHeader("Content-Disposition",
                       "attachment; filename=nandi-coredump.elf");
    _server.setContentLength(size);
    _server.send(200, "application/octet-stream", "");

    uint8_t buffer[512];
    for (size_t sent = 0; sent < size; sent += sizeof(buffer)) {
      const size_t chunk =
          (size - sent) > sizeof(buffer) ? sizeof(buffer) : (size - sent);
      if (esp_partition_read(partition, offset + sent, buffer, chunk) !=
          ESP_OK) {
        break;
      }
      _server.sendContent((const char *)buffer, chunk);
      esp_task_wdt_reset();
    }
  });

  ElegantOTA.onStart([this]() { _bleLock.stop(); });

  // The HTTP server is started lazily by startWebServer() once an interface
  // (SoftAP or STA) is up. Starting it here would assert inside lwIP because
  // the TCP/IP stack is not initialised while Wi-Fi is off.
}

void WebServerManager::loop() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!_staConnected) {
      _staConnected = true;
      // Serve the web UI over the STA link too (e.g. http://nandi.local).
      _wifiActive = true;
      debug.event(DIAG_EVENT_WIFI_STA_CONNECT, (uint32_t)WiFi.status());
      if (MDNS.begin("nandi")) {
        Serial.println("mDNS responder started: http://nandi.local");
        debug.event(DIAG_EVENT_WIFI_MDNS, 1);
      } else {
        debug.event(DIAG_EVENT_WIFI_MDNS, 0);
      }
      Serial.print("WiFi STA Connected! IP Address: ");
      Serial.println(WiFi.localIP());
    }
  } else {
    if (_staConnected) {
      _staConnected = false;
      debug.event(DIAG_EVENT_WIFI_STA_DISCONNECT, (uint32_t)WiFi.status());
    }
  }

  // The auto-update check is independent of a permanent STA connection.
  // checkAutoUpdate() connects to the saved AP only when it is safe and then
  // disconnects again.
  // Never bring the Wi-Fi radio up while a BLE client is connected or the
  // ignition is on: that coexistence start is what crashed the chip. An
  // explicit OTA check from the BLE admin still works when the user asks.
  if (!_bleLock.isConnected() && !_relay.isOn() &&
      millis() - _lastAutoCheckMs > 300000) { // Periodic check every 5 minutes
    _lastAutoCheckMs = millis();
    checkAutoUpdate();
  }

  if (_wifiActive) {
    _server.handleClient();
    ElegantOTA.loop();

    if (WiFi.softAPgetStationNum() > 0) {
      _lastActivityMs = millis();
    } else if (_apActive && millis() - _lastActivityMs > WIFI_AP_TIMEOUT_MS &&
               millis() >= _serviceModeUntil && !_triggerCloudUpdate &&
               !_relay.isOn() && !_bleLock.isConnected()) {
      Serial.println("WiFi AP timeout reached (3 min). Stopping SoftAP only; "
                     "Wi-Fi driver stays alive so BLE is not disturbed.");
      // Do NOT call WiFi.mode(WIFI_OFF) here. On ESP32, tearing down the
      // Wi-Fi driver while BLE is active can reset or hang the chip. Stopping
      // just the SoftAP saves power and leaves the BLE link untouched.
      // Also never touch the radio while the ignition is ON or a phone is
      // connected: that is exactly the coexistence case that caused resets.
      WiFi.softAPdisconnect(true);
      _apActive = false;
      // Keep serving the web UI over an active STA link. Only stop handling
      // requests when there is no AP and no STA left to serve.
      if (WiFi.status() != WL_CONNECTED) {
        _wifiActive = false;
      }
      debug.event(DIAG_EVENT_WIFI_AP_OFF, 0);
    }
  }

  if (_triggerCloudUpdate) {
    _triggerCloudUpdate = false;
    handleCloudUpdate();
  }

  if (_triggerOtaCheck) {
    _triggerOtaCheck = false;
    checkAutoUpdate(true);
  }
}

bool WebServerManager::ensureStaConnected(uint16_t timeoutSeconds) {
  if (WiFi.status() == WL_CONNECTED) {
    return true;
  }
  if (_wifiSsid.length() == 0) {
    return false;
  }

  Serial.print("Connecting WiFi STA for OTA: ");
  Serial.println(_wifiSsid);
  WiFi.begin(_wifiSsid.c_str(), _wifiPass.c_str());

  const unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED &&
         millis() - start < timeoutSeconds * 1000UL) {
    esp_task_wdt_reset();
    delay(250);
  }

  if (WiFi.status() == WL_CONNECTED) {
    _staConnected = true;
    _wifiActive = true;
    startWebServer();
    debug.event(DIAG_EVENT_WIFI_STA_CONNECT, (uint32_t)WiFi.status());
    return true;
  }

  WiFi.disconnect(false, false);
  _staConnected = false;
  debug.event(DIAG_EVENT_WIFI_STA_DISCONNECT, (uint32_t)WiFi.status());
  return false;
}

static void parseSemVer(String s, int &major, int &minor) {
  s.trim();
  while (s.startsWith("v") || s.startsWith("V") || s.startsWith("-") || s.startsWith(" ")) {
    s = s.substring(1);
  }
  int dot = s.indexOf('.');
  if (dot >= 0) {
    major = s.substring(0, dot).toInt();
    minor = s.substring(dot + 1).toInt();
  } else {
    int val = s.toInt();
    if (val >= 7) {
      major = 0;
      minor = val - 6; // legacy integer: 7 -> 0.1, 8 -> 0.2, etc.
    } else {
      major = 0;
      minor = val;
    }
  }
}

void WebServerManager::checkAutoUpdate(bool manual) {
  if (_wifiSsid.length() == 0) {
    Serial.println("OTA skipped: Wi-Fi credentials are not configured.");
    return;
  }

  debug.setStage(DIAG_STAGE_OTA);

  // Do not disturb a user who is currently using the web UI (automatic checks
  // only; a manual check started from the BLE admin is explicit).
  if (!manual && _apActive && WiFi.softAPgetStationNum() > 0) {
    return;
  }

  // Never update a running motorcycle. A firmware update reboots the MCU and
  // drops the ignition relay, so only do this when the ignition is OFF.
  if (_relay.isOn()) {
    Serial.println("OTA skipped: ignition relay is ON.");
    return;
  }
  if (!manual && _bleLock.isConnected()) {
    Serial.println("Auto-update skipped: BLE client connected.");
    return;
  }
  if (!manual && millis() < AUTO_OTA_MIN_UPTIME_MS) {
    return;
  }
  if (!ensureStaConnected(manual ? 20 : 15)) {
    Serial.println("OTA skipped: WiFi STA connection failed.");
    return;
  }

  Serial.println("Checking GitHub for firmware updates...");

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(5);
  HTTPClient http;
  http.setTimeout(8000);

  _otaInProgress = true;
  _otaPercent = 0;

  if (http.begin(client, VERSION_CHECK_URL)) {
    esp_task_wdt_reset();
    int httpCode = http.GET();
    esp_task_wdt_reset();
    if (httpCode == HTTP_CODE_OK) {
      String payload = http.getString();
      payload.trim();

      int remoteMajor = 0, remoteMinor = 0;
      parseSemVer(payload, remoteMajor, remoteMinor);

      Serial.printf("GitHub Version: %s -> %d.%d (Current: %s / %d.%d)\n",
                    payload.c_str(), remoteMajor, remoteMinor,
                    FIRMWARE_VERSION, FIRMWARE_VERSION_MAJOR, FIRMWARE_VERSION_MINOR);

      bool isNewer = (remoteMajor > FIRMWARE_VERSION_MAJOR) ||
                     (remoteMajor == FIRMWARE_VERSION_MAJOR && remoteMinor > FIRMWARE_VERSION_MINOR);

      if (isNewer) {
        Serial.println("New version detected on GitHub! Starting auto-update...");
        debug.event(DIAG_EVENT_OTA_AVAILABLE, (uint32_t)(remoteMajor * 1000 + remoteMinor));
        String label = payload;
        if (label == "7") label = "v-0.1";
        else if (label == "8") label = "v-0.2";
        else if (!label.startsWith("v")) label = "v-" + label;
        _display.showOTAMessage("NEW VERSION " + label + "!");
        delay(2000);
        handleCloudUpdate();
      } else {
        Serial.println("Firmware is up to date.");
      }
    } else {
      Serial.printf("Version check HTTP error: %d\n", httpCode);
      debug.event(DIAG_EVENT_OTA_CHECK, (uint32_t)httpCode);
    }
    http.end();
  } else {
    Serial.println("Unable to connect to version check URL.");
    debug.event(DIAG_EVENT_OTA_CHECK, 0xFFFFFFFF);
  }

  // Do not leave a background STA connection running after the OTA check.
  // Tearing down an active STA link while BLE is connected is a known ESP32
  // coexistence crash, so keep the link if the bike is running.
  if (WiFi.status() == WL_CONNECTED) {
    if (!_bleLock.isConnected() && !_relay.isOn()) {
      WiFi.disconnect(false, false);
      _staConnected = false;
      debug.event(DIAG_EVENT_WIFI_STA_DISCONNECT, (uint32_t)WiFi.status());
    }
  }
  _otaInProgress = false;
  _otaPercent = -1;
  esp_task_wdt_reset();
}

void WebServerManager::handleCloudUpdate() {
  if (_relay.isOn()) {
    Serial.println("Cloud update refused: ignition relay is ON.");
    _display.showOTAMessage("IGNITION ON!");
    delay(2000);
    debug.event(DIAG_EVENT_OTA_SKIP, 4);
    return;
  }

  Serial.println("Starting HTTP Cloud Update...");
  _display.showOTAMessage("Connecting WiFi...");
  debug.setStage(DIAG_STAGE_OTA);
  debug.event(DIAG_EVENT_OTA_START, 0);

  // 1. Connect to WiFi without stopping BLE so relay stays active
  Serial.print("Connecting to Home WiFi: ");
  Serial.println(_wifiSsid);

  if (!ensureStaConnected(20)) {
    Serial.println("\nFailed to connect to WiFi. Reverting to AP mode.");
    _display.showOTAMessage("WiFi Fail!");
    debug.event(DIAG_EVENT_OTA_FAIL, 1);
    delay(2000);
    return;
  }

  Serial.println("\nWiFi Connected! Downloading update from URL...");
  Serial.println(_firmwareUrl);
  _display.showOTAProgress(0);
  _otaLastLoggedPercent = -1;

  // 2. Launch secure HTTPS client for GitHub (bypassing SSL verification for convenience)
  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(15);

  // 3. Trigger HTTP Update with progress on OLED display
  httpUpdate.rebootOnUpdate(true);
  httpUpdate.onProgress([this](int cur, int total) {
    esp_task_wdt_reset();
    int percent = (cur * 100) / total;
    _display.showOTAProgress(percent);
    Serial.printf("Update progress: %d%%\n", percent);
    if (percent == 100 || percent >= _otaLastLoggedPercent + 10) {
      _otaLastLoggedPercent = percent;
      debug.event(DIAG_EVENT_OTA_PROGRESS, (uint32_t)percent);
    }
  });

  t_httpUpdate_return ret = httpUpdate.update(client, _firmwareUrl);

  if (ret == HTTP_UPDATE_FAILED) {
    Serial.printf("HTTP Update failed (%d): %s\n", httpUpdate.getLastError(),
                  httpUpdate.getLastErrorString().c_str());
    _display.showOTAMessage("Update Failed!");
    debug.event(DIAG_EVENT_OTA_FAIL, (uint32_t)httpUpdate.getLastError());
    delay(3000);
  }

  if (WiFi.status() == WL_CONNECTED) {
    if (!_bleLock.isConnected() && !_relay.isOn()) {
      WiFi.disconnect(false, false);
      _staConnected = false;
      debug.event(DIAG_EVENT_WIFI_STA_DISCONNECT, (uint32_t)WiFi.status());
    }
  }
}
