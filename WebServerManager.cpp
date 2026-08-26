#include "WebServerManager.h"
#include <HTTPUpdate.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

WebServerManager::WebServerManager(RelayController &relay, BleLock &bleLock,
                                   GPSManager &gps, DHTManager &dht, DisplayManager &display)
    : _relay(relay), _bleLock(bleLock), _gps(gps), _dht(dht), _display(display), _server(80) {}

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

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("Nandi", "oprst8090");
  _wifiActive = true;
  _wifiOnTime = millis();
  _lastActivityMs = millis();

  if (_wifiSsid.length() > 0) {
    Serial.print("Connecting background WiFi STA: ");
    Serial.println(_wifiSsid);
    WiFi.begin(_wifiSsid.c_str(), _wifiPass.c_str());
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

  ElegantOTA.onStart([this]() { _bleLock.stop(); });

  ElegantOTA.begin(&_server);
  _server.begin();
  Serial.println("Web server started.");
}

void WebServerManager::loop() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!_staConnected) {
      _staConnected = true;
      if (MDNS.begin("nandi")) {
        Serial.println("mDNS responder started: http://nandi.local");
      }
      Serial.print("WiFi STA Connected! IP Address: ");
      Serial.println(WiFi.localIP());
      _lastAutoCheckMs = millis();
      checkAutoUpdate();
    } else if (millis() - _lastAutoCheckMs > 300000) { // Periodic check every 5 minutes
      _lastAutoCheckMs = millis();
      checkAutoUpdate();
    }
  } else {
    _staConnected = false;
  }

  if (_wifiActive) {
    _server.handleClient();
    ElegantOTA.loop();

    if (WiFi.softAPgetStationNum() > 0) {
      _lastActivityMs = millis();
    } else if (millis() - _lastActivityMs > WIFI_AP_TIMEOUT_MS && !_triggerCloudUpdate && !_staConnected) {
      Serial.println("WiFi AP timeout reached (3 min). Disabling AP mode to save power.");
      WiFi.softAPdisconnect(true);
      if (!_staConnected) {
        WiFi.mode(WIFI_OFF);
        _wifiActive = false;
      } else {
        WiFi.mode(WIFI_STA);
      }
    }
  }

  if (_triggerCloudUpdate) {
    _triggerCloudUpdate = false;
    handleCloudUpdate();
  }
}

void WebServerManager::checkAutoUpdate() {
  if (WiFi.status() != WL_CONNECTED) return;
  Serial.println("Checking GitHub for firmware updates...");

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (http.begin(client, VERSION_CHECK_URL)) {
    int httpCode = http.GET();
    if (httpCode == HTTP_CODE_OK) {
      String payload = http.getString();
      payload.trim();
      int remoteVer = payload.toInt();
      Serial.printf("GitHub Version: %d (Current: %d)\n", remoteVer, FIRMWARE_VERSION_NUM);

      if (remoteVer > FIRMWARE_VERSION_NUM) {
        Serial.println("New version detected on GitHub! Starting auto-update...");
        _display.showOTAMessage("NEW VERSION v-" + String(remoteVer) + "!");
        delay(2000);
        handleCloudUpdate();
      } else {
        Serial.println("Firmware is up to date.");
      }
    } else {
      Serial.printf("Version check HTTP error: %d\n", httpCode);
    }
    http.end();
  } else {
    Serial.println("Unable to connect to version check URL.");
  }
}

void WebServerManager::handleCloudUpdate() {
  Serial.println("Starting HTTP Cloud Update...");
  _display.showOTAMessage("Connecting WiFi...");

  // 1. Connect to WiFi without stopping BLE so relay stays active
  Serial.print("Connecting to Home WiFi: ");
  Serial.println(_wifiSsid);

  if (WiFi.status() != WL_CONNECTED) {
    WiFi.disconnect();
    WiFi.mode(WIFI_AP_STA); // Keep AP active, but act as client too
    WiFi.begin(_wifiSsid.c_str(), _wifiPass.c_str());

    int retries = 0;
    while (WiFi.status() != WL_CONNECTED && retries < 20) {
      delay(1000);
      Serial.print(".");
      retries++;
    }
  }

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\nFailed to connect to WiFi. Reverting to AP mode.");
    _display.showOTAMessage("WiFi Fail!");
    delay(2000);
    WiFi.mode(WIFI_AP);
    return;
  }

  Serial.println("\nWiFi Connected! Downloading update from URL...");
  Serial.println(_firmwareUrl);
  _display.showOTAProgress(0);

  // 2. Launch secure HTTPS client for GitHub (bypassing SSL verification for convenience)
  WiFiClientSecure client;
  client.setInsecure();

  // 3. Trigger HTTP Update with progress on OLED display
  httpUpdate.rebootOnUpdate(true);
  httpUpdate.onProgress([this](int cur, int total) {
    int percent = (cur * 100) / total;
    _display.showOTAProgress(percent);
    Serial.printf("Update progress: %d%%\n", percent);
  });

  t_httpUpdate_return ret = httpUpdate.update(client, _firmwareUrl);

  if (ret == HTTP_UPDATE_FAILED) {
    Serial.printf("HTTP Update failed (%d): %s\n", httpUpdate.getLastError(),
                  httpUpdate.getLastErrorString().c_str());
    _display.showOTAMessage("Update Failed!");
    delay(3000);
    WiFi.mode(WIFI_AP);
  }
}
