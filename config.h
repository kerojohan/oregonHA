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
const bool USE_DEEP_SLEEP = false;
const bool CONTINUOUS_REUSE_LAST_TEMP = true;
const uint32_t WATCHDOG_TIMEOUT_SEC = 15;
const uint32_t MAX_BOOT_RUNTIME_SEC = 75;

// -------------------- Fuente de temperatura HTTP --------------------
const char* TEMPERATURE_URL = "http://192.168.1.230:8080/";
const uint16_t TEMPERATURE_HTTP_TIMEOUT_MS = 3000;

// -------------------- Temperatura (prep antes del envío RF) --------------------
const uint32_t TEMP_PREP_SEC = 35;

// -------------------- Backend RF --------------------
enum RFBackend : uint8_t {
  RF_BACKEND_FS1000A = 0,
  RF_BACKEND_CC1101 = 1
};

const RFBackend RF_BACKEND = RF_BACKEND_CC1101;

// -------------------- Oregon TX --------------------
const int TX_GPIO = 4;  // CC1101 GDO0
const uint8_t OREGON_CHANNEL = 1;
const uint8_t OREGON_DEVICE_ID = 247;
const uint8_t OREGON_ROLLING_CODE = 0x2;
const uint16_t OREGON_HIGH_US = 496;
const uint16_t OREGON_LOW_US  = 480;
const uint16_t OREGON_GAP_US  = 8714;
const uint8_t OREGON_FRAME_REPEATS = 2;
const uint8_t OREGON_SEND_BURSTS = 2;
const uint16_t OREGON_BURST_GAP_MS = 9000;
const uint8_t OREGON_LATE_SEND_GRACE_SEC = 6;
const uint32_t OREGON_CONTINUOUS_PERIOD_SEC = 39;
const uint32_t OREGON_CONTINUOUS_PERIOD_MS = 39000;
const uint64_t OREGON_PHASE_REFERENCE_MS = 1795428591910ULL;
const uint32_t OREGON_PHASE_ANCHOR_VERSION = 3;
const bool OREGON_PERSIST_TX_PHASE = true;
const bool OREGON_SEND_IMMEDIATELY = false;
const bool OREGON_SEND_BOOT_FRAME = false;
const float OREGON_BOOT_TEMP_C = 21.0f;
const bool RF_VERBOSE_LOG = false;

// -------------------- CC1101 (SPI) --------------------
const int CC1101_SCK_GPIO = 18;
const int CC1101_MISO_GPIO = 19;
const int CC1101_MOSI_GPIO = 23;
const int CC1101_CSN_GPIO = 5;
const uint8_t CC1101_TX_POWER_DBM = 10;
const uint32_t CC1101_SPI_HZ = 4000000;
const uint16_t CC1101_ASYNC_DATA_RATE_BPS = 2000;
const bool CC1101_INVERT_DATA = true;
const uint8_t CC1101_PKTCTRL0_VALUE = 0x32;
const uint8_t CC1101_IOCFG0_VALUE = 0x2E;
const uint16_t CC1101_STX_SETTLE_US = 150;
const uint8_t CC1101_FREQ2_VALUE = 0x10;
const uint8_t CC1101_FREQ1_VALUE = 0xB0;
const uint8_t CC1101_FREQ0_VALUE = 0x71;
const uint32_t CC1101_RECOVER_EVERY_SENDS = 0;
const uint32_t AUTO_RESTART_HOURS = 0;

// -------------------- NTP --------------------
const char* NTP_SERVER = "pool.ntp.org";
const long GMT_OFFSET_SEC = 3600;  // GMT+1 (España)
const int DAYLIGHT_OFFSET_SEC = 0;  // Ajustar según horario de verano (0 o 3600)

#endif
