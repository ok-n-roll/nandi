#pragma once

#include <Arduino.h>
#include <WebServer.h>
#include <ElegantOTA.h>
#include "RelayController.h"
#include "BleLock.h"
#include "GPSManager.h"
#include "DHTManager.h"
#include "DisplayManager.h"
#include "Config.h"

class WebServerManager {
public:
  WebServerManager(RelayController &relay, BleLock &bleLock, GPSManager &gps, DHTManager &dht, DisplayManager &display);
  void begin();
  void loop();

  // Used by the BLE administration service.
  bool setWifiCredentials(const String &ssid, const String &pass);
  String wifiSsid() const { return _wifiSsid; }
  bool isApActive() const { return _apActive; }
  bool isStaConnected() const { return _staConnected; }
  String staIp() const;
  bool isOtaInProgress() const { return _otaInProgress; }
  int otaProgress() const { return _otaPercent; }
  void startServiceMode(unsigned long durationMs);
  void requestOtaCheck();

private:
  void startWebServer();
  void handleCloudUpdate();
  void checkAutoUpdate(bool manual = false);
  bool ensureStaConnected(uint16_t timeoutSeconds);

  RelayController &_relay;
  BleLock &_bleLock;
  GPSManager &_gps;
  DHTManager &_dht;
  DisplayManager &_display;
  WebServer _server;

  bool _triggerCloudUpdate = false;
  bool _triggerOtaCheck = false;
  bool _wifiActive = false;
  bool _apActive = false;
  bool _staConnected = false;
  bool _webStarted = false;
  bool _otaInProgress = false;
  int _otaPercent = -1;
  unsigned long _wifiOnTime = 0;
  unsigned long _lastActivityMs = 0;
  unsigned long _lastAutoCheckMs = 0;
  unsigned long _serviceModeUntil = 0;
  int _otaLastLoggedPercent = -1;
  String _wifiSsid;
  String _wifiPass;
  String _firmwareUrl;
};

