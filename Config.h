#pragma once

#include <Arduino.h>

const int RELAY_PIN = 4;
const int CLEAR_OWNER_PIN =
    0; // Hold BOOT/GPIO0 LOW while reset to forget the paired iPhone.

const char *const OTA_HOSTNAME = "Nandi";
const char *const OTA_PASSWORD = "oprst8090";

const char *const BLE_DEVICE_NAME = "Nandi";
const char *const FIRMWARE_VERSION = "v-0.1";
const int FIRMWARE_VERSION_MAJOR = 0;
const int FIRMWARE_VERSION_MINOR = 1;
const int FIRMWARE_VERSION_NUM = 7; // legacy counter: v-6 was 6, v-0.1 is 7
const char *const VERSION_CHECK_URL = "https://raw.githubusercontent.com/ok-n-roll/nandi/main/version.txt";

// Most relay modules are active HIGH. Change this to LOW if your relay is
// active LOW.
const int RELAY_ACTIVE_LEVEL = HIGH;
const uint32_t OWNER_RESET_VERSION = 3;
const unsigned long UNKNOWN_AUTH_TIMEOUT_MS = 30000;
const unsigned long FIRST_OWNER_AUTH_TIMEOUT_MS = 30000;
const unsigned long RELAY_OFF_GRACE_MS = 60000; // 60 seconds grace period before shutting relay off on BLE drop
const unsigned long RELAY_RECOVERY_GRACE_MS = 180000; // keep ignition ON for 3 min after an unexpected MCU reset
const unsigned long WIFI_AP_TIMEOUT_MS = 180000; // 3 minutes AP timeout to prevent overheating
const unsigned long AUTO_OTA_MIN_UPTIME_MS = 900000; // Auto OTA only after 15 min, ignition OFF
const unsigned long SERVICE_MODE_DURATION_MS = 900000; // 15 min Wi-Fi window opened from the BLE admin

// BLE administration service (Web Bluetooth). 16-bit UUIDs keep the
// advertising packet small so it fits next to the HID service.
// Service FFE0, telemetry FFE1 (notify), command FFE2 (write),
// response FFE3 (notify).
const char *const BLE_ADMIN_SERVICE_UUID = "FFE0";
const char *const BLE_ADMIN_TELEMETRY_UUID = "FFE1";
const char *const BLE_ADMIN_COMMAND_UUID = "FFE2";
const char *const BLE_ADMIN_RESPONSE_UUID = "FFE3";
const uint8_t BLE_ADMIN_CHUNK_PAYLOAD = 17; // 20-byte notification: type+seq+total+17

// Task watchdog. A panic reset here kills ignition, so by default we only log
// a warning and keep the relay state. A real panic/exception still reboots.
const uint32_t WDT_TIMEOUT_MS = 15000;
const bool WDT_TRIGGER_PANIC = false;

// Hardware pins
const int DHT_PIN = 33;
const int DISPLAY_SCL_PIN = 26;
const int DISPLAY_SDA_PIN = 25;
// GPS pins (assumes UART2)
const int GPS_RX_PIN = 16; // RX2
const int GPS_TX_PIN = 17; // TX2

