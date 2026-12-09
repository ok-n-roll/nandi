#pragma once
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "GPSManager.h"
#include "DHTManager.h"

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

class DisplayManager {
public:
    DisplayManager(int scl, int sda);
    void begin();
    void update(GPSManager& gps, DHTManager& dht);
    void setPower(bool on);
    void showOTAProgress(int percent);
    void showOTAMessage(const String &msg);
    void showBootInfo(const String &title, const String &line1,
                      const String &line2, const String &line3,
                      const String &line4);

private:
    Adafruit_SSD1306 _display;
    int _scl;
    int _sda;
    int _animationFrame = 0;
    unsigned long _lastAnimationChange = 0;
    bool _isPoweredOn = true;
    bool _initialized = false;
};

