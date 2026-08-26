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

private:
  void handleCloudUpdate();
  void checkAutoUpdate();
  void connectWifiSTA();

  RelayController &_relay;
  BleLock &_bleLock;
  GPSManager &_gps;
  DHTManager &_dht;
  DisplayManager &_display;
  WebServer _server;

  bool _triggerCloudUpdate = false;
  bool _wifiActive = true;
  bool _staConnected = false;
  unsigned long _wifiOnTime = 0;
  unsigned long _lastActivityMs = 0;
  unsigned long _lastAutoCheckMs = 0;
  String _wifiSsid;
  String _wifiPass;
  String _firmwareUrl;
};

