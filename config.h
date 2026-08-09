/*
 * Configuración para ESP32-C3 Oregon HA (oregonHA)
 */

#ifndef CONFIG_H
#define CONFIG_H

#include "secrets.h"

// -------------------- WiFi --------------------
const char* WIFI_SSID = SECRET_WIFI_SSID;
const char* WIFI_PASSWORD = SECRET_WIFI_PASSWORD;

// -------------------- Sleep --------------------
const bool USE_DEEP_SLEEP = false; // debug: mantener despierto y emitir en continuo
const uint32_t CONTINUOUS_TX_INTERVAL_MS = 5000;
const bool CONTINUOUS_REUSE_LAST_TEMP = true;

// -------------------- OTA (Arduino IDE) --------------------
const bool OTA_ENABLED = true;
const uint32_t OTA_WINDOW_SEC = 90;  // ventana de actualización al arrancar
const char* OTA_HOSTNAME = "oregonha";

const bool DIAGNOSTIC_SERVER_ENABLED = true;
const uint16_t DIAGNOSTIC_SERVER_PORT = 80;
#ifdef SECRET_OTA_PASSWORD
const char* OTA_PASSWORD = SECRET_OTA_PASSWORD;
#else
const char* OTA_PASSWORD = "";
#endif

// -------------------- Home Assistant REST --------------------
const char* HA_URL = "http://192.168.1.39:8123";
#ifndef SECRET_HA_TOKEN
#define SECRET_HA_TOKEN "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiI5OWZlNzY5YjAwMzM0NTY3YjllMzgwNDk4MGNiOGVmOSIsImlhdCI6MTc2OTg0NDkwNywiZXhwIjoyMDg1MjA0OTA3fQ.gdr2ulYw4ijILOeGexGyQuvWkRl1CDfFZtlwSsr9eV0"
#endif
const char* HA_TOKEN = SECRET_HA_TOKEN;
const char* HA_TEMP_ENTITY_ID = "sensor.bth01_9e69_temperature";

// -------------------- Temperatura (prep antes del envío RF) --------------------
const uint32_t TEMP_PREP_SEC = 10; // margen para WiFi + HA antes del slot RF

// -------------------- Backend RF --------------------
enum RFBackend : uint8_t {
  RF_BACKEND_FS1000A = 0,
  RF_BACKEND_CC1101 = 1
};

const RFBackend RF_BACKEND = RF_BACKEND_CC1101;

// -------------------- Oregon TX --------------------
const int TX_GPIO = 4;  // FS1000A DATA o CC1101 GDO0 (modo async serial)
const uint8_t OREGON_CHANNEL = 1;
const uint8_t OREGON_DEVICE_ID = 144;
const uint8_t OREGON_ROLLING_CODE = 0x2;
const uint16_t OREGON_HIGH_US = 471;
const uint16_t OREGON_LOW_US  = 506;
const uint16_t OREGON_GAP_US  = 8714;

// -------------------- CC1101 (SPI) --------------------
const int CC1101_SCK_GPIO = 6;
const int CC1101_MISO_GPIO = 5;
const int CC1101_MOSI_GPIO = 7;
const int CC1101_CSN_GPIO = 10;
const uint8_t CC1101_TX_POWER_DBM = 10;
const uint32_t CC1101_SPI_HZ = 4000000;
const uint16_t CC1101_ASYNC_DATA_RATE_BPS = 2000;

// -------------------- NTP --------------------
const char* NTP_SERVER = "pool.ntp.org";
const long GMT_OFFSET_SEC = 3600;  // GMT+1 (España)
const int DAYLIGHT_OFFSET_SEC = 0;  // Ajustar según horario de verano (0 o 3600)

#endif
