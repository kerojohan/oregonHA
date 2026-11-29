/*
 * ESP32-C3 + Home Assistant + Oregon RF (oregonHA)
 *
 * Lee temperatura desde HA y la emite por RF (FS1000A).
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoOTA.h>
#include <SPI.h>
#include <Preferences.h>
#include "esp_task_wdt.h"
#include "driver/rmt_tx.h"
#include "driver/gpio.h"
#include "esp_wifi.h"
#include <time.h>
#include <sys/time.h>
#include "config.h"

// -------------------- RTC Memory para persistencia --------------------
RTC_DATA_ATTR int bootCount = 0;
RTC_DATA_ATTR uint64_t nextTempEpoch = 0;
RTC_DATA_ATTR float lastTempC = NAN;
RTC_DATA_ATTR bool lastTempValid = false;

static Preferences g_prefs;
static bool g_timeOk = false;
static uint32_t g_tempPeriodSec = 0;
static portMUX_TYPE g_tempMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool g_temperatureTaskStarted = false;
static TaskHandle_t g_temperatureTaskHandle = nullptr;
static uint64_t g_nextContinuousEpochMs = 0;
static uint64_t g_phaseAnchorMs = 0;
static bool g_continuousPhaseReady = false;
static bool g_continuousAnchorValid = false;
static bool g_otaReady = false;
static volatile bool g_otaUpdating = false;


// -------------------- Prototipos --------------------
bool conectarWiFi();
bool sincronizarNTP();
uint32_t getTempPeriodSec();
uint64_t align_next_epoch(uint64_t now, uint32_t period_sec);
void esperarHastaEpoch(uint64_t targetEpoch);
uint32_t logPhaseMs(const char* name, uint32_t startMs);
bool obtenerTemperaturaHTTP(float &tempC);
void startTemperatureTask();
void temperatureTask(void* parameter);
void iniciarOTA();
bool initRFBackend();
void sendOregonFrame(float temp_c, uint8_t channel, uint8_t device_id, uint8_t nib7);
void entrarDeepSleep(uint64_t tiempoSegundos);
void loadLastTemp();
void saveLastTemp(float tempC);
void printPersistentDiagnostics();
void recordRfFailure(uint8_t code, uint8_t marcstate);
void resetWatchdog();
void serviceOTA();
void delayWithWatchdog(uint32_t ms);
void maybeScheduledRestart(uint32_t nextSendMs);
uint64_t currentEpochMs();
uint64_t loadLastSendEpochMs();
void saveLastSendEpochMs(uint64_t epochMs);
uint64_t loadPhaseAnchorMs();
void savePhaseAnchorMs(uint64_t epochMs);
uint64_t nextSendEpochMs(uint64_t nowMs, uint64_t lastMs);
uint64_t nextPhaseSlotMs(uint64_t nowMs, uint64_t anchorMs);


void setup() {
  Serial.begin(115200);
  delay(500);

  uint32_t bootStartMs = millis();
  bootCount++;
  Serial.println();
  Serial.println("================================");
  Serial.println("ESP32-C3 OREGON HTTP TX");
  Serial.printf("Boot #%d\n", bootCount);
  Serial.println("================================");
  printPersistentDiagnostics();
  pinMode(TX_GPIO, OUTPUT);
  digitalWrite(TX_GPIO, LOW);

  if (USE_DEEP_SLEEP) {
    esp_timer_create_args_t restartTimerArgs = {
      .callback = [](void*) { ESP.restart(); },
      .arg = nullptr,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "restart"
    };
    esp_timer_handle_t restartTimer;
    if (esp_timer_create(&restartTimerArgs, &restartTimer) == ESP_OK) {
      esp_timer_start_once(restartTimer, MAX_BOOT_RUNTIME_SEC * 1000000ULL);
    }
  }

  esp_task_wdt_config_t wdtConfig = {
    .timeout_ms = WATCHDOG_TIMEOUT_SEC * 1000,
    .idle_core_mask = 0,
    .trigger_panic = true
  };
  esp_task_wdt_init(&wdtConfig);
  esp_task_wdt_add(NULL);

  uint32_t phaseStart = millis();
  while (!initRFBackend()) {
    Serial.println("ERROR: No se pudo inicializar el backend RF");
    if (USE_DEEP_SLEEP) entrarDeepSleep(60);
    delayWithWatchdog(1000);
  }
  logPhaseMs("init RF", phaseStart);

  loadLastTemp();

  uint64_t now = (uint64_t)time(nullptr);
  g_timeOk = (now > 1600000000ULL);

  phaseStart = millis();
  bool wifiOk = conectarWiFi();
  logPhaseMs("WiFi", phaseStart);
  if (!USE_DEEP_SLEEP) {
    iniciarOTA();
    g_tempPeriodSec = getTempPeriodSec();
    if (wifiOk) {
      sincronizarNTP();
      now = (uint64_t)time(nullptr);
      g_timeOk = (now > 1600000000ULL);
    }
    if (g_timeOk && OREGON_PERSIST_TX_PHASE) {
      uint64_t nowMs = currentEpochMs();
      uint64_t anchorMs = loadPhaseAnchorMs();
      if (anchorMs == 0) {
        anchorMs = OREGON_PHASE_REFERENCE_MS;
        savePhaseAnchorMs(anchorMs);
      }
      if (anchorMs > 0 && anchorMs < nowMs) {
        g_phaseAnchorMs = anchorMs;
        g_nextContinuousEpochMs = nextPhaseSlotMs(nowMs, g_phaseAnchorMs);
        g_continuousAnchorValid = true;
      } else {
        g_phaseAnchorMs = 0;
        g_nextContinuousEpochMs = 0;
        g_continuousAnchorValid = false;
      }
      g_continuousPhaseReady = g_continuousAnchorValid;
    }
    startTemperatureTask();
    return;
  }

  if (!g_timeOk && wifiOk) {
    phaseStart = millis();
    sincronizarNTP();
    logPhaseMs("NTP", phaseStart);
    now = (uint64_t)time(nullptr);
    g_timeOk = (now > 1600000000ULL);
  }

  g_tempPeriodSec = getTempPeriodSec();
  if (g_timeOk && OREGON_PERSIST_TX_PHASE) {
    uint64_t nowMs = now * 1000ULL;
    uint64_t lastMs = loadLastSendEpochMs();
    if (lastMs > nowMs - (uint64_t)g_tempPeriodSec * 1000ULL && lastMs < nowMs) {
      nextTempEpoch = (nextSendEpochMs(nowMs, lastMs) + 999ULL) / 1000ULL;
    }
  }
  if (g_timeOk && nextTempEpoch == 0) nextTempEpoch = align_next_epoch(now, g_tempPeriodSec);

  if (g_timeOk) {
    uint64_t tempPrepEpoch = (nextTempEpoch > TEMP_PREP_SEC) ? (nextTempEpoch - TEMP_PREP_SEC) : nextTempEpoch;
    Serial.printf("Diag now=%llu nextTempEpoch=%llu prepEpoch=%llu\n", now, nextTempEpoch, tempPrepEpoch);
    if (now < tempPrepEpoch) {
      uint64_t sleepSec = tempPrepEpoch - now;
      Serial.printf("Diag sleepSec=%llu\n", sleepSec);
      if (USE_DEEP_SLEEP) {
        WiFi.disconnect(true);
        entrarDeepSleep(sleepSec);
      }
      uint64_t delayMs = sleepSec * 1000ULL;
      if (delayMs > 60000ULL) delayMs = 60000ULL;
      delayWithWatchdog((uint32_t)delayMs);
    }
  }

  float tempC = NAN;
  phaseStart = millis();
  bool tempOk = obtenerTemperaturaHTTP(tempC);
  logPhaseMs("consulta HTTP", phaseStart);
  if (tempOk) {
    tempC = roundf(tempC * 10.0f) / 10.0f;
    lastTempC = tempC;
    lastTempValid = true;
    saveLastTemp(tempC);
  } else if (lastTempValid) {
    tempC = lastTempC;
    Serial.println("Temperatura no disponible, usando última conocida");
  } else {
    tempC = OREGON_BOOT_TEMP_C;
    lastTempC = tempC;
    lastTempValid = true;
    Serial.println("Temperatura no disponible y sin histórico, usando OREGON_BOOT_TEMP_C");
  }

  now = (uint64_t)time(nullptr);
  if (g_timeOk) {
    int64_t retraso = (int64_t)now - (int64_t)nextTempEpoch;
    Serial.printf("Diag now=%llu nextTempEpoch=%llu retraso=%lld\n", now, nextTempEpoch, retraso);
    if (retraso > (int64_t)OREGON_LATE_SEND_GRACE_SEC) {
      do {
        nextTempEpoch += g_tempPeriodSec;
      } while (now > nextTempEpoch + OREGON_LATE_SEND_GRACE_SEC);
      Serial.printf("Slot tardío, saltando a nextTempEpoch=%llu\n", nextTempEpoch);
    }
    if (now < nextTempEpoch) {
      Serial.printf("Esperando a epoch %llu para enviar temperatura\n", nextTempEpoch);
      esperarHastaEpoch(nextTempEpoch);
    }
  }

  logPhaseMs("boot", bootStartMs);
  Serial.println("\n--- Enviando Oregon ---");
  phaseStart = millis();
  sendOregonFrame(tempC, OREGON_CHANNEL, OREGON_DEVICE_ID, OREGON_ROLLING_CODE);
  logPhaseMs("transmisión RF completa", phaseStart);

  if (g_timeOk) {
    nextTempEpoch += g_tempPeriodSec;
    if (OREGON_PERSIST_TX_PHASE) saveLastSendEpochMs(currentEpochMs());
  }

  if (USE_DEEP_SLEEP) {
    if (g_timeOk) {
      now = (uint64_t)time(nullptr);
      uint64_t nextWake = (nextTempEpoch > TEMP_PREP_SEC) ? (nextTempEpoch - TEMP_PREP_SEC) : nextTempEpoch;
      uint64_t sleepSec = (nextWake > now) ? (nextWake - now) : 1;
      Serial.printf("Diag now=%llu nextTempEpoch=%llu sleepSec=%llu\n", now, nextTempEpoch, sleepSec);
      WiFi.disconnect(true);
      entrarDeepSleep(sleepSec);
    } else {
      WiFi.disconnect(true);
      entrarDeepSleep(g_tempPeriodSec);
    }
  } else {
    Serial.println("Deep sleep desactivado: modo continuo");
  }
}

void loop() {
  serviceOTA();
  if (USE_DEEP_SLEEP) {
    ESP.restart();
  }
  static uint32_t nextSendMs = millis() + OREGON_CONTINUOUS_PERIOD_MS;
  static bool phaseInitialized = false;
  static bool recoveryFramePending = false;
  static bool recoveryFrameSent = false;
  if (!phaseInitialized && g_continuousPhaseReady && g_timeOk) {
    if (g_continuousAnchorValid) {
      const uint64_t nowMs = currentEpochMs();
      const int64_t waitMs = (int64_t)g_nextContinuousEpochMs - (int64_t)nowMs;
      nextSendMs = millis() + (uint32_t)(waitMs > 0 ? waitMs : 1);
      phaseInitialized = true;
    } else if (OREGON_SEND_IMMEDIATELY) {
      recoveryFramePending = true;
      phaseInitialized = true;
    }
  }
  if (recoveryFramePending) {
    nextSendMs = millis();
    recoveryFramePending = false;
    recoveryFrameSent = true;
  }
  if (!phaseInitialized && !g_continuousPhaseReady && OREGON_SEND_IMMEDIATELY) {
    recoveryFramePending = true;
    phaseInitialized = true;
  }
  if (!g_timeOk || !g_continuousPhaseReady || !g_continuousAnchorValid) {
    serviceOTA();
    resetWatchdog();
    delay(100);
    return;
  }
  int32_t waitMs = (int32_t)(nextSendMs - millis());
  while (waitMs > 100) {
    serviceOTA();
    resetWatchdog();
    uint32_t chunkMs = waitMs > 250 ? 250 : (uint32_t)waitMs;
    vTaskDelay(pdMS_TO_TICKS(chunkMs));
    waitMs = (int32_t)(nextSendMs - millis());
  }
  ArduinoOTA.handle();
  resetWatchdog();
  while ((int32_t)(nextSendMs - millis()) > 0) {
    serviceOTA();
    resetWatchdog();
    delay(1);
  }

  if (RF_BACKEND == RF_BACKEND_FS1000A) taskDISABLE_INTERRUPTS();

  float tempC = NAN;
  bool tempValid = false;
  portENTER_CRITICAL(&g_tempMux);
  tempC = lastTempC;
  tempValid = lastTempValid;
  portEXIT_CRITICAL(&g_tempMux);
  if (tempValid && !isnan(tempC)) {
    tempC = roundf(tempC * 10.0f) / 10.0f;
  } else {
    tempC = OREGON_BOOT_TEMP_C;
  }

  const uint64_t scheduledEpochMs = g_nextContinuousEpochMs;
  const uint64_t emitEpochMs = currentEpochMs();
  Serial.printf("TX_SLOT scheduled_ms=%llu emit_ms=%llu delta_ms=%lld\n",
                scheduledEpochMs, emitEpochMs,
                (long long)((int64_t)emitEpochMs - (int64_t)scheduledEpochMs));
  Serial.println("\n--- Enviando Oregon ---");
  sendOregonFrame(tempC, OREGON_CHANNEL, OREGON_DEVICE_ID, OREGON_ROLLING_CODE);
  Serial.printf("TX_DONE epoch_ms=%llu\n", currentEpochMs());
  if (RF_BACKEND == RF_BACKEND_FS1000A) taskENABLE_INTERRUPTS();
  nextSendMs += OREGON_CONTINUOUS_PERIOD_MS;
  while ((int32_t)(millis() - nextSendMs) >= 0) {
    nextSendMs += OREGON_CONTINUOUS_PERIOD_MS;
  }
  if (g_timeOk && OREGON_PERSIST_TX_PHASE) {
    if (recoveryFrameSent && g_continuousAnchorValid) {
      const uint64_t nowMs = currentEpochMs();
      const int64_t waitMs = (int64_t)g_nextContinuousEpochMs - (int64_t)nowMs;
      nextSendMs = millis() + (uint32_t)(waitMs > 0 ? waitMs : 1);
    } else {
      g_nextContinuousEpochMs = scheduledEpochMs + OREGON_CONTINUOUS_PERIOD_MS;
      saveLastSendEpochMs(scheduledEpochMs);
    }
  }
  recoveryFrameSent = false;
  maybeScheduledRestart(nextSendMs);
}

// -------------------- Funciones --------------------
bool conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  Serial.println("\n--- Conectando WiFi ---");
  Serial.printf("SSID: %s\n", WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  esp_wifi_set_ps(WIFI_PS_NONE);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int intentos = 0;
  while (WiFi.status() != WL_CONNECTED && intentos < 30) {
    delayWithWatchdog(500);
    Serial.print(".");
    intentos++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi conectado!");
    Serial.printf("IP: %s\n", WiFi.localIP().toString().c_str());
    Serial.printf("RSSI: %d dBm\n", WiFi.RSSI());
    return true;
  }

  Serial.println("\nERROR: No se pudo conectar a WiFi");
  return false;
}

bool sincronizarNTP() {
  Serial.println("\n--- Sincronizando hora NTP ---");
  configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER);

  struct tm timeinfo;
  int intentos = 0;
  while (!getLocalTime(&timeinfo) && intentos < 10) {
    Serial.print(".");
    delayWithWatchdog(500);
    intentos++;
  }

  if (intentos < 10) {
    char timeString[64];
    strftime(timeString, sizeof(timeString), "%A, %B %d %Y %H:%M:%S", &timeinfo);
    Serial.println("\nHora sincronizada: " + String(timeString));
    return true;
  }

  Serial.println("\nERROR: No se pudo obtener la hora NTP");
  return false;
}

uint64_t currentEpochMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)tv.tv_usec / 1000ULL;
}

uint64_t loadLastSendEpochMs() {
  g_prefs.begin("oregon", true);
  uint64_t epochMs = g_prefs.getULong64("last_tx_ms", 0);
  g_prefs.end();
  return epochMs;
}

uint64_t loadPhaseAnchorMs() {
  g_prefs.begin("oregon", true);
  uint32_t version = g_prefs.getUInt("phase_ver", 0);
  uint64_t epochMs = version == OREGON_PHASE_ANCHOR_VERSION ? g_prefs.getULong64("phase_ms", 0) : 0;
  g_prefs.end();
  return epochMs;
}

void savePhaseAnchorMs(uint64_t epochMs) {
  g_prefs.begin("oregon", false);
  g_prefs.putUInt("phase_ver", OREGON_PHASE_ANCHOR_VERSION);
  g_prefs.putULong64("phase_ms", epochMs);
  g_prefs.end();
}

void saveLastSendEpochMs(uint64_t epochMs) {
  g_prefs.begin("oregon", false);
  g_prefs.putULong64("last_tx_ms", epochMs);
  g_prefs.end();
}

uint64_t nextSendEpochMs(uint64_t nowMs, uint64_t lastMs) {
  const uint64_t periodMs = OREGON_CONTINUOUS_PERIOD_MS;
  uint64_t nextMs = lastMs + periodMs;
  while (nextMs <= nowMs + 50ULL) nextMs += periodMs;
  return nextMs;
}

uint64_t nextPhaseSlotMs(uint64_t nowMs, uint64_t anchorMs) {
  const uint64_t periodMs = OREGON_CONTINUOUS_PERIOD_MS;
  const uint64_t referenceMs = OREGON_PHASE_REFERENCE_MS != 0 ? OREGON_PHASE_REFERENCE_MS : anchorMs;
  if (referenceMs == 0 || nowMs <= referenceMs) return referenceMs;
  const uint64_t elapsedMs = nowMs - referenceMs;
  const uint64_t slots = elapsedMs / periodMs + 1ULL;
  return referenceMs + slots * periodMs;
}

void loadLastTemp() {
  g_prefs.begin("oregon", true);
  lastTempValid = g_prefs.getBool("valid", lastTempValid);
  if (lastTempValid) {
    lastTempC = g_prefs.getFloat("temp", lastTempC);
  }
  g_prefs.end();
}

void saveLastTemp(float tempC) {
  g_prefs.begin("oregon", false);
  g_prefs.putFloat("temp", tempC);
  g_prefs.putBool("valid", true);
  g_prefs.end();
}

void printPersistentDiagnostics() {
  g_prefs.begin("oregon", true);
  const uint32_t failures = g_prefs.getUInt("rf_failures", 0);
  const uint8_t code = g_prefs.getUChar("rf_fail_code", 0);
  const uint8_t marcstate = g_prefs.getUChar("rf_fail_marc", 0);
  const uint64_t whenMs = g_prefs.getULong64("rf_fail_ms", 0);
  const uint32_t phaseVersion = g_prefs.getUInt("phase_ver", 0);
  const uint64_t phaseMs = g_prefs.getULong64("phase_ms", 0);
  g_prefs.end();
  Serial.printf("Diag reset=%d rf_failures=%lu last_rf_code=%u last_marc=0x%02X last_rf_ms=%llu phase_ver=%lu phase_ms=%llu\n",
                (int)esp_reset_reason(), (unsigned long)failures, code, marcstate, whenMs,
                (unsigned long)phaseVersion, phaseMs);
}

void recordRfFailure(uint8_t code, uint8_t marcstate) {
  g_prefs.begin("oregon", false);
  const uint32_t failures = g_prefs.getUInt("rf_failures", 0) + 1;
  g_prefs.putUInt("rf_failures", failures);
  g_prefs.putUChar("rf_fail_code", code);
  g_prefs.putUChar("rf_fail_marc", marcstate);
  g_prefs.putULong64("rf_fail_ms", currentEpochMs());
  g_prefs.end();
}

void resetWatchdog() {
  if (esp_task_wdt_status(NULL) == ESP_OK) {
    esp_task_wdt_reset();
  }
}

void serviceOTA() {
  if (g_otaReady) ArduinoOTA.handle();
}

void delayWithWatchdog(uint32_t ms) {
  const uint32_t stepMs = 20;
  while (ms > 0) {
    serviceOTA();
    resetWatchdog();
    uint32_t chunk = ms > stepMs ? stepMs : ms;
    delay(chunk);
    ms -= chunk;
  }
  serviceOTA();
  resetWatchdog();
}

void maybeScheduledRestart(uint32_t nextSendMs) {
  if (AUTO_RESTART_HOURS == 0) return;
  const uint32_t restartMs = AUTO_RESTART_HOURS * 60UL * 60UL * 1000UL;
  if (millis() < restartMs) return;
  if ((uint32_t)(nextSendMs - millis()) < 15000UL) return;
  ESP.restart();
}

uint32_t getTempPeriodSec() {
  uint32_t segundos = 43;
  if (OREGON_CHANNEL == 1) {
    segundos = 39;
  } else if (OREGON_CHANNEL == 2) {
    segundos = 41;
  } else if (OREGON_CHANNEL == 4) {
    segundos = 43;
  }
  return segundos;
}

uint64_t align_next_epoch(uint64_t now, uint32_t period_sec) {
  uint64_t slots = now / period_sec;
  return (slots + 1) * (uint64_t)period_sec;
}

void esperarHastaEpoch(uint64_t targetEpoch) {
  while (true) {
    uint64_t now = (uint64_t)time(nullptr);
    if (now >= targetEpoch) break;
    uint64_t diff = targetEpoch - now;
    if (diff > 1) {
      delayWithWatchdog(200);
    } else {
      delayWithWatchdog(10);
    }
  }
}

uint32_t logPhaseMs(const char* name, uint32_t startMs) {
  uint32_t elapsed = millis() - startMs;
  Serial.printf("Diag fase %s=%lu ms\n", name, (unsigned long)elapsed);
  return elapsed;
}

// ---------------------------------------------------------------------------
// OREGON TX (FS1000A)
// ---------------------------------------------------------------------------

static const uint16_t P_TABLE[10] = {
  0x000, 0x075, 0x0EA, 0x09F, 0x0B5,
  0x0C0, 0x05F, 0x02A, 0x06B, 0x01E
};

static const int8_t  M_MIN_E = -16;
static const int8_t  M_MAX_E =  54;

static const uint16_t M_TABLE[71] = {
  0x2A1, 0x252, 0x203, 0x2B5, 0x2E4, 0x217, 0x246, 0x29A,
  0x2CB, 0x2F7, 0x2A6, 0x255, 0x204, 0x2B2, 0x2E3, 0x210,
  0x2C2, 0x148, 0x1BB, 0x1EA, 0x15C, 0x10D, 0x1FE, 0x1AF,
  0x193, 0x1C2, 0x11E, 0x14F, 0x1BC, 0x236, 0x280, 0x10A,
  0x1F9, 0x1A8, 0x194, 0x866, 0x2CC, 0x146, 0x1B5, 0x1E4,
  0x152, 0x103, 0x1F0, 0x1A1, 0x246, 0x1CC, 0x110, 0x141,
  0x1B2, 0x1E3, 0x8F6, 0x8A7, 0x854, 0x805, 0x839, 0x868,
  0x8C6, 0x897, 0x864, 0x835, 0x883, 0x8D2, 0x821, 0x870,
  0x84C, 0x81D, 0x162, 0x133, 0x863, 0x191, 0x884
};

static void temp_to_e_d(float temp_c, int &e, int &d) {
  e = (int)temp_c;
  float absT = fabsf(temp_c);
  int t10 = (int)roundf(absT * 10.0f);
  int abs_e = abs(e);
  d = t10 - abs_e * 10;
}

static uint8_t calc_ec40_crc_byte7(float temp_c, uint8_t channel, uint8_t q) {
  int e, d;
  temp_to_e_d(temp_c, e, d);
  if (d < 0) d = 0;
  if (d > 9) d = 9;

  uint8_t values[3] = {
    (uint8_t)(((channel & 0x0F) << 4) | (q & 0x0F)),
    (uint8_t)(((d & 0x0F) << 4) | (abs(e) % 10)),
    (uint8_t)(((abs(e) / 10) << 4) | (temp_c < 0.0f ? 0x08 : 0x00))
  };
  uint8_t crc = 0x4A;
  for (uint8_t i = 0; i < 3; ++i) {
    crc ^= values[i];
    for (uint8_t bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
  }
  uint8_t value = crc ^ 0x59;
  return (uint8_t)(((value << 4) & 0xF0) | ((value >> 4) & 0x0F));
}

static uint8_t calc_os21_checksum(const uint8_t msg[8]) {
  uint8_t s = 0;
  for (int i = 0; i < 6; ++i) {
    uint8_t b = msg[i];
    s += (uint8_t)((b >> 4) + (b & 0x0F));
  }
  s &= 0xFF;
  uint8_t high = (s & 0xF0) >> 4;
  uint8_t low  = (s & 0x0F);
  return (uint8_t)((low << 4) | high);
}

static void temp_to_bcd_bytes(float temp_c, uint8_t &msg4, uint8_t &msg5) {
  uint8_t sign_bit = 0;
  if (temp_c < 0.0f) {
    sign_bit = 1;
    temp_c = -temp_c;
  }

  int t10 = (int)roundf(temp_c * 10.0f);
  int d0  = t10 % 10;
  int ent = t10 / 10;
  int u   = ent % 10;
  int d1  = (ent / 10) % 10;

  msg4 = (uint8_t)((d0 & 0x0F) << 4) | (uint8_t)(u & 0x0F);

  int hundreds      = 0;
  uint8_t lowNibble = (uint8_t)((sign_bit << 3) | (hundreds & 0x07));
  msg5 = (uint8_t)((d1 & 0x0F) << 4) | lowNibble;
}

static void build_ec40_post(float temp_c, uint8_t channel, uint8_t device_id, uint8_t msg[8]) {
  msg[0] = 0xEC;
  msg[1] = 0x40;

  uint8_t id_low  = (uint8_t)(device_id & 0x0F);
  uint8_t id_high = (uint8_t)(device_id & 0xF0);

  msg[2] = (uint8_t)(((channel & 0x0F) << 4) | id_low);
  msg[3] = id_high;

  temp_to_bcd_bytes(temp_c, msg[4], msg[5]);

  const uint8_t q = 0x8;
  msg[3] = (uint8_t)((msg[3] & 0xF0) | q);
  msg[6] = calc_os21_checksum(msg);
  msg[7] = calc_ec40_crc_byte7(temp_c, channel, q);
}

static void reflect_nibbles(const uint8_t *in, uint8_t *out, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    uint8_t b = in[i];
    out[i] = (uint8_t)(((b & 0x0F) << 4) | (b >> 4));
  }
}

static void build_raw_from_payload(const uint8_t payload_bytes[8], char *out_hex) {
  uint8_t reflected[8];
  reflect_nibbles(payload_bytes, reflected, 8);

  const uint8_t header_bytes[5] = { 0x55, 0x55, 0x55, 0x55, 0x99 };

  uint8_t all_bits[168];
  int idx = 0;

  for (int i = 0; i < 5; ++i) {
    uint8_t b = header_bytes[i];
    for (int bit = 7; bit >= 0; --bit) {
      all_bits[idx++] = (uint8_t)((b >> bit) & 0x01);
    }
  }

  for (int bi = 0; bi < 8; ++bi) {
    uint8_t byte = reflected[bi];
    for (int j = 0; j < 8; ++j) {
      uint8_t bit = (uint8_t)((byte >> j) & 0x01);
      if (bit == 0) {
        all_bits[idx++] = 1;
        all_bits[idx++] = 0;
      } else {
        all_bits[idx++] = 0;
        all_bits[idx++] = 1;
      }
    }
  }

  const char HEXC[] = "0123456789ABCDEF";
  int out_pos = 0;
  for (int i = 0; i < 168; i += 8) {
    uint8_t val = 0;
    for (int j = 0; j < 8; ++j) {
      val |= (uint8_t)(all_bits[i + j] << (7 - j));
    }
    out_hex[out_pos++] = HEXC[(val >> 4) & 0x0F];
    out_hex[out_pos++] = HEXC[val & 0x0F];
  }
  out_hex[out_pos] = '\0';
}

static void hex_string_to_bits(const char* hex, uint8_t* bits, int& bitlen) {
  bitlen = 0;
  while (*hex && *(hex + 1)) {
    char byte_str[3] = {hex[0], hex[1], 0};
    uint8_t byte = (uint8_t)strtol(byte_str, nullptr, 16);
    for (int i = 7; i >= 0; i--) {
      bits[bitlen++] = (byte >> i) & 0x01;
    }
    hex += 2;
  }
}

struct RFTiming {
  uint16_t high_us;
  uint16_t low_us;
  uint16_t gap_us;
  uint8_t repeats;
};

class RFInterface {
public:
  virtual ~RFInterface() = default;
  virtual bool init() = 0;
  virtual bool transmitBits(const uint8_t* bitstream, int bitlen, const RFTiming& timing) = 0;
  virtual const char* name() const = 0;
};

static void build_raw_ook_bits(const char* hexstr, uint8_t* bits, int& bitlen) {
  hex_string_to_bits(hexstr, bits, bitlen);
}

class RFRmtBase : public RFInterface {
public:
  explicit RFRmtBase(int data_gpio) : m_dataGpio(data_gpio) {}

  bool init() override {
    if (m_txChan && m_copyEncoder) return true;

    rmt_tx_channel_config_t tx_config = {
      .gpio_num = (gpio_num_t)m_dataGpio,
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = 1000000,
      .mem_block_symbols = 64,
      .trans_queue_depth = 4,
    };

    if (rmt_new_tx_channel(&tx_config, &m_txChan) != ESP_OK) return false;
    rmt_copy_encoder_config_t copy_cfg = {};
    if (rmt_new_copy_encoder(&copy_cfg, &m_copyEncoder) != ESP_OK) return false;
    if (rmt_enable(m_txChan) != ESP_OK) return false;
    return true;
  }

  bool transmitBits(const uint8_t* bitstream, int bitlen, const RFTiming& timing) override {
    if (!m_txChan || !m_copyEncoder || !bitstream || bitlen <= 0) {
      recordRfFailure(1, 0);
      return false;
    }

    rmt_symbol_word_t items[512];
    if (bitlen > (int)(sizeof(items) / sizeof(items[0]))) return false;

    const uint8_t highLevel = invertData() ? 0 : 1;
    const uint8_t lowLevel = invertData() ? 1 : 0;
    for (int i = 0; i < bitlen; ++i) {
      if (bitstream[i]) {
        items[i].level0 = highLevel;
        items[i].duration0 = timing.high_us;
        items[i].level1 = lowLevel;
        items[i].duration1 = timing.low_us;
      } else {
        items[i].level0 = lowLevel;
        items[i].duration0 = timing.low_us;
        items[i].level1 = highLevel;
        items[i].duration1 = timing.high_us;
      }
    }

    delayMicroseconds(timing.gap_us);
    for (uint8_t i = 0; i < timing.repeats; ++i) {
      if (!beforeBurst()) {
        recordRfFailure(2, 0);
        recoverAfterFailure();
        return false;
      }
      rmt_transmit_config_t tx_cfg = {
        .loop_count = 0
      };
      if (rmt_transmit(m_txChan, m_copyEncoder, items, bitlen * sizeof(rmt_symbol_word_t), &tx_cfg) != ESP_OK) {
        recordRfFailure(3, 0);
        afterBurst();
        recoverAfterFailure();
        return false;
      }
      if (rmt_tx_wait_all_done(m_txChan, 2000) != ESP_OK) {
        recordRfFailure(4, 0);
        rmt_disable(m_txChan);
        rmt_enable(m_txChan);
        afterBurst();
        recoverAfterFailure();
        return false;
      }
      if (!afterBurst()) {
        recordRfFailure(5, 0);
        recoverAfterFailure();
        return false;
      }
      if (i + 1 < timing.repeats) delayMicroseconds(timing.gap_us);
    }
    recoverAfterTransmit();
    return true;
  }

protected:
  virtual void recoverAfterTransmit() {}
  virtual bool beforeBurst() { return true; }
  virtual bool afterBurst() { return true; }
  virtual void recoverAfterFailure() {}
  virtual bool invertData() const { return false; }

  int m_dataGpio;
  rmt_channel_handle_t m_txChan = NULL;
  rmt_encoder_handle_t m_copyEncoder = NULL;
};

class RF_FS1000A : public RFRmtBase {
public:
  explicit RF_FS1000A(int data_gpio) : RFRmtBase(data_gpio) {}
  const char* name() const override { return "FS1000A-RMT"; }
};

// CC1101 registers and commands
static const uint8_t CC1101_IOCFG2   = 0x00;
static const uint8_t CC1101_IOCFG0   = 0x02;
static const uint8_t CC1101_FIFOTHR  = 0x03;
static const uint8_t CC1101_PKTLEN   = 0x06;
static const uint8_t CC1101_PKTCTRL1 = 0x07;
static const uint8_t CC1101_PKTCTRL0 = 0x08;
static const uint8_t CC1101_FSCTRL1  = 0x0B;
static const uint8_t CC1101_FSCTRL0  = 0x0C;
static const uint8_t CC1101_FREQ2    = 0x0D;
static const uint8_t CC1101_FREQ1    = 0x0E;
static const uint8_t CC1101_FREQ0    = 0x0F;
static const uint8_t CC1101_MDMCFG4  = 0x10;
static const uint8_t CC1101_MDMCFG3  = 0x11;
static const uint8_t CC1101_MDMCFG2  = 0x12;
static const uint8_t CC1101_DEVIATN  = 0x15;
static const uint8_t CC1101_MCSM0    = 0x18;
static const uint8_t CC1101_FREND0   = 0x22;
static const uint8_t CC1101_PARTNUM  = 0x30;
static const uint8_t CC1101_VERSION  = 0x31;
static const uint8_t CC1101_MARCSTATE = 0x35;
static const uint8_t CC1101_PATABLE  = 0x3E;

static const uint8_t CC1101_WRITE_BURST = 0x40;
static const uint8_t CC1101_READ_SINGLE = 0x80;
static const uint8_t CC1101_READ_BURST = 0xC0;
static const uint8_t CC1101_SRES = 0x30;
static const uint8_t CC1101_SCAL = 0x33;
static const uint8_t CC1101_STX = 0x35;
static const uint8_t CC1101_SIDLE = 0x36;
static const uint8_t CC1101_SFTX = 0x3B;

static void cc1101ComputeDrateRegisters(uint16_t target_bps, uint8_t &mdmcfg4, uint8_t &mdmcfg3) {
  uint32_t bestError = UINT32_MAX;
  uint8_t bestE = 0;
  uint8_t bestM = 0;

  for (uint8_t e = 0; e < 16; ++e) {
    for (uint16_t m = 0; m < 256; ++m) {
      uint32_t drate = (uint32_t)((((uint64_t)(256 + m)) << e) * 26000000ULL / 268435456ULL);
      uint32_t error = (drate > target_bps) ? (drate - target_bps) : (target_bps - drate);
      if (error < bestError) {
        bestError = error;
        bestE = e;
        bestM = (uint8_t)m;
      }
    }
  }

  mdmcfg4 = (uint8_t)(0xF0 | (bestE & 0x0F));
  mdmcfg3 = bestM;
}

class RF_CC1101 : public RFRmtBase {
public:
  RF_CC1101(int data_gpio, int csn_gpio, int sck_gpio, int miso_gpio, int mosi_gpio)
    : RFRmtBase(data_gpio),
      m_csnGpio(csn_gpio),
      m_sckGpio(sck_gpio),
      m_misoGpio(miso_gpio),
      m_mosiGpio(mosi_gpio) {}

  bool init() override {
    pinMode(m_csnGpio, OUTPUT);
    digitalWrite(m_csnGpio, HIGH);
    pinMode(m_misoGpio, INPUT);

    m_spi.begin(m_sckGpio, m_misoGpio, m_mosiGpio, m_csnGpio);
    if (!reset()) {
      Serial.println("CC1101: reset fallido");
      return false;
    }
    configureRadio();
    setTxPower(CC1101_TX_POWER_DBM);
    if (!strobe(CC1101_SCAL)) {
      Serial.println("CC1101: calibración fallida");
      return false;
    }
    delayWithWatchdog(2);
    if (!strobe(CC1101_SIDLE)) {
      Serial.println("CC1101: no entra en IDLE");
      return false;
    }

    Serial.printf("CC1101: IOCFG0=0x%02X, MDMCFG4=0x%02X, MDMCFG3=0x%02X\n",
                  readReg(CC1101_IOCFG0), readReg(CC1101_MDMCFG4), readReg(CC1101_MDMCFG3));

    return RFRmtBase::init();
  }

  const char* name() const override { return "CC1101-SPI-ASYNC"; }

protected:
  void recoverAfterTransmit() override {
    if (CC1101_RECOVER_EVERY_SENDS == 0) return;
    if (++m_sendCount % CC1101_RECOVER_EVERY_SENDS != 0) return;
    strobe(CC1101_SIDLE);
    configureRadio();
    setTxPower(CC1101_TX_POWER_DBM);
    strobe(CC1101_SCAL);
    delayMicroseconds(1000);
    strobe(CC1101_SIDLE);
  }

  bool invertData() const override { return CC1101_INVERT_DATA; }

  bool beforeBurst() override {
    if (!strobe(CC1101_SIDLE)) return false;
    if (!strobe(CC1101_SFTX)) return false;
    if (!strobe(CC1101_STX)) return false;
    delayMicroseconds(CC1101_STX_SETTLE_US);
    uint8_t state = 0;
    const uint32_t txStart = micros();
    do {
      state = readStatusReg(CC1101_MARCSTATE) & 0x1F;
      if (state == 0x13) break;
      delayMicroseconds(100);
    } while ((micros() - txStart) < 3000);
    if (state != 0x13) {
      Serial.printf("CC1101: TX no confirmado, MARCSTATE=0x%02X\n", state);
      recordRfFailure(6, state);
      return false;
    }
    resetWatchdog();
    return true;
  }

  bool afterBurst() override {
    return strobe(CC1101_SIDLE);
  }

  void recoverAfterFailure() override {
    Serial.printf("CC1101: recuperando tras fallo RF, MARCSTATE=0x%02X\n",
                  readStatusReg(CC1101_MARCSTATE) & 0x1F);
    if (!reset()) return;
    configureRadio();
    setTxPower(CC1101_TX_POWER_DBM);
    strobe(CC1101_SCAL);
    delayWithWatchdog(2);
    strobe(CC1101_SIDLE);
  }

 private:
  bool select() {
    digitalWrite(m_csnGpio, LOW);
    return waitMisoLow();
  }

  void deselect() {
    digitalWrite(m_csnGpio, HIGH);
  }

  bool waitMisoLow() {
    uint32_t start = micros();
    while (digitalRead(m_misoGpio) == HIGH) {
      if ((micros() - start) > 1000) {
        return false;
      }
    }
    return true;
  }

  void writeReg(uint8_t addr, uint8_t value) {
    if (!select()) {
      Serial.printf("CC1101: timeout SPI write reg 0x%02X\n", addr);
      deselect();
      return;
    }
    m_spi.beginTransaction(m_spiSettings);
    m_spi.transfer(addr);
    m_spi.transfer(value);
    m_spi.endTransaction();
    deselect();
  }

  void writeBurst(uint8_t addr, const uint8_t* data, size_t len) {
    if (!select()) {
      Serial.printf("CC1101: timeout SPI write burst 0x%02X\n", addr);
      deselect();
      return;
    }
    m_spi.beginTransaction(m_spiSettings);
    m_spi.transfer(addr | CC1101_WRITE_BURST);
    for (size_t i = 0; i < len; ++i) {
      m_spi.transfer(data[i]);
    }
    m_spi.endTransaction();
    deselect();
  }

  uint8_t readReg(uint8_t addr) {
    return readRegWithFlags(addr, CC1101_READ_SINGLE);
  }

  uint8_t readStatusReg(uint8_t addr) {
    return readRegWithFlags(addr, CC1101_READ_BURST);
  }

  uint8_t readRegWithFlags(uint8_t addr, uint8_t flags) {
    if (!select()) {
      Serial.printf("CC1101: timeout SPI read reg 0x%02X\n", addr);
      deselect();
      return 0;
    }
    m_spi.beginTransaction(m_spiSettings);
    m_spi.transfer(addr | flags);
    const uint8_t value = m_spi.transfer(0x00);
    m_spi.endTransaction();
    deselect();
    return value;
  }

  bool strobe(uint8_t cmd) {
    if (!select()) {
      Serial.printf("CC1101: timeout SPI strobe 0x%02X\n", cmd);
      deselect();
      return false;
    }
    m_spi.beginTransaction(m_spiSettings);
    m_spi.transfer(cmd);
    m_spi.endTransaction();
    deselect();
    return true;
  }

  bool reset() {
    deselect();
    delayMicroseconds(5);
    if (!select()) {
      Serial.println("CC1101: timeout SPI pre-reset");
      deselect();
      return false;
    }
    delayMicroseconds(10);
    deselect();
    delayMicroseconds(41);
    if (!select()) {
      Serial.println("CC1101: timeout SPI reset");
      deselect();
      return false;
    }
    m_spi.beginTransaction(m_spiSettings);
    m_spi.transfer(CC1101_SRES);
    m_spi.endTransaction();
    const bool ready = waitMisoLow();
    deselect();
    return ready;
  }

  void configureRadio() {
    uint8_t mdmcfg4 = 0;
    uint8_t mdmcfg3 = 0;
    cc1101ComputeDrateRegisters(CC1101_ASYNC_DATA_RATE_BPS, mdmcfg4, mdmcfg3);

    writeReg(CC1101_IOCFG2, 0x2E);
    // En TX asíncrono el dato entra por GDO0; dejarlo en alta impedancia
    // evita que el propio CC1101 lo conduzca fuera de la ventana de TX.
    writeReg(CC1101_IOCFG0, CC1101_IOCFG0_VALUE);
    writeReg(CC1101_FIFOTHR, 0x47);
    writeReg(CC1101_PKTLEN, 0xFF);
    writeReg(CC1101_PKTCTRL1, 0x00);
    writeReg(CC1101_PKTCTRL0, CC1101_PKTCTRL0_VALUE);
    writeReg(CC1101_FSCTRL1, 0x06);
    writeReg(CC1101_FSCTRL0, 0x00);

    // 433.92 MHz @ 26 MHz crystal -> FREQ = 0x10B071
    writeReg(CC1101_FREQ2, CC1101_FREQ2_VALUE);
    writeReg(CC1101_FREQ1, CC1101_FREQ1_VALUE);
    writeReg(CC1101_FREQ0, CC1101_FREQ0_VALUE);

    // OOK asíncrono: la entrada por GDO0 debe seguir la celda Oregon
    // (~500 us por símbolo, ~2 kbps).
    writeReg(CC1101_MDMCFG4, mdmcfg4);
    writeReg(CC1101_MDMCFG3, mdmcfg3);
    writeReg(CC1101_MDMCFG2, 0x30);
    writeReg(CC1101_DEVIATN, 0x00);

    // Autocal al pasar a TX y front-end TX activo
    writeReg(CC1101_MCSM0, 0x18);
    writeReg(CC1101_FREND0, 0x11);

    Serial.printf("CC1101: target drate=%u bps -> MDMCFG4=0x%02X MDMCFG3=0x%02X\n",
                  CC1101_ASYNC_DATA_RATE_BPS, mdmcfg4, mdmcfg3);
  }

  void setTxPower(uint8_t power_dbm) {
    uint8_t pa = 0xC0; // ~10 dBm en 433 MHz (tabla TI)
    if (power_dbm <= 0) {
      pa = 0x60;
    } else if (power_dbm <= 5) {
      pa = 0x84;
    } else if (power_dbm <= 7) {
      pa = 0xC8;
    }
    writeBurst(CC1101_PATABLE, &pa, 1);
  }

  SPIClass m_spi;
  SPISettings m_spiSettings = SPISettings(CC1101_SPI_HZ, MSBFIRST, SPI_MODE0);
  int m_csnGpio;
  int m_sckGpio;
  int m_misoGpio;
  int m_mosiGpio;
  uint32_t m_sendCount = 0;
};

static RF_CC1101 g_rfCc1101(TX_GPIO, CC1101_CSN_GPIO, CC1101_SCK_GPIO, CC1101_MISO_GPIO, CC1101_MOSI_GPIO);
static RF_FS1000A g_rfFs1000a(TX_GPIO);
static RFInterface* g_rf = nullptr;

bool initRFBackend() {
  if (RF_BACKEND == RF_BACKEND_CC1101) {
    g_rf = &g_rfCc1101;
  } else {
    g_rf = &g_rfFs1000a;
  }

  bool ok = g_rf->init();
  if (ok) {
    Serial.printf("RF backend: %s\n", g_rf->name());
  }
  return ok;
}

void sendOregonFrame(float temp_c, uint8_t channel, uint8_t device_id, uint8_t nib7) {
  (void)nib7;
  uint8_t payload_bytes[8];
  build_ec40_post(temp_c, channel, device_id, payload_bytes);

  char raw_hex[43];
  build_raw_from_payload(payload_bytes, raw_hex);

  if (RF_VERBOSE_LOG) {
    Serial.print(F("Temp: "));
    Serial.print(temp_c, 1);
    Serial.print(F("°C, CH: "));
    Serial.print(channel);
    Serial.print(F(", House: "));
    Serial.println(device_id);
    Serial.printf("OREGON raw: %s\n", raw_hex);
  }

  uint8_t bits[512];
  int bitlen = 0;
  build_raw_ook_bits(raw_hex, bits, bitlen);

  const RFTiming timing = { OREGON_HIGH_US, OREGON_LOW_US, OREGON_GAP_US, OREGON_FRAME_REPEATS };

  for (uint8_t burst = 0; burst < OREGON_SEND_BURSTS; ++burst) {
    if (RF_VERBOSE_LOG) Serial.printf("RF burst %u/%u\n", burst + 1, OREGON_SEND_BURSTS);
    if (!g_rf || !g_rf->transmitBits(bits, bitlen, timing)) {
      Serial.println("ERROR: fallo en transmisión RF");
    }
    if (burst + 1 < OREGON_SEND_BURSTS) delayWithWatchdog(OREGON_BURST_GAP_MS);
  }
}

void startTemperatureTask() {
  if (g_temperatureTaskStarted) return;
  BaseType_t ok = xTaskCreatePinnedToCore(temperatureTask, "temperature", 8192, nullptr, 1, &g_temperatureTaskHandle, 0);
  if (ok == pdPASS) {
    g_temperatureTaskStarted = true;
  } else {
    Serial.println("Temperatura: no se pudo crear tarea separada");
  }
}

void iniciarOTA() {
  ArduinoOTA.setHostname("oregon-http");
  ArduinoOTA.setPort(3232);
#ifdef SECRET_OTA_PASSWORD
  ArduinoOTA.setPassword(SECRET_OTA_PASSWORD);
#endif
  ArduinoOTA.onStart([]() {
    g_otaUpdating = true;
    if (g_temperatureTaskHandle) vTaskSuspend(g_temperatureTaskHandle);
    Serial.println("OTA: inicio");
  });
  ArduinoOTA.onProgress([](unsigned int, unsigned int) {
    resetWatchdog();
  });
  ArduinoOTA.onEnd([]() {
    Serial.println("OTA: fin");
  });
  ArduinoOTA.onError([](ota_error_t error) {
    g_otaUpdating = false;
    if (g_temperatureTaskHandle) vTaskResume(g_temperatureTaskHandle);
    Serial.printf("OTA: error %u\n", (unsigned)error);
  });
  ArduinoOTA.begin();
  g_otaReady = true;
  Serial.printf("OTA preparada en %s\n", WiFi.localIP().toString().c_str());
}

void temperatureTask(void* parameter) {
  (void)parameter;
  for (;;) {
    if (g_otaUpdating) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (WiFi.status() != WL_CONNECTED) conectarWiFi();
    float tempC = NAN;
    if (obtenerTemperaturaHTTP(tempC)) {
      tempC = roundf(tempC * 10.0f) / 10.0f;
      portENTER_CRITICAL(&g_tempMux);
      lastTempC = tempC;
      lastTempValid = true;
      portEXIT_CRITICAL(&g_tempMux);
      saveLastTemp(tempC);
    }
    vTaskDelay(pdMS_TO_TICKS(10000));
  }
}

bool obtenerTemperaturaHTTP(float &tempC) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Temperatura: WiFi no conectado");
    return false;
  }

  Serial.printf("\n--- Leyendo temperatura HTTP ---\nGET %s\n", TEMPERATURE_URL);

  HTTPClient http;
  http.setConnectTimeout(TEMPERATURE_HTTP_TIMEOUT_MS);
  http.setTimeout(TEMPERATURE_HTTP_TIMEOUT_MS);
  if (!http.begin(TEMPERATURE_URL)) {
    Serial.println("Temperatura: URL inválida");
    return false;
  }

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("Temperatura HTTP error: %d\n", code);
    http.end();
    return false;
  }

  String payload = http.getString();
  http.end();
  payload.trim();

  char* endPtr = nullptr;
  float value = strtof(payload.c_str(), &endPtr);
  if (endPtr == payload.c_str() || *endPtr != '\0' || !isfinite(value)) {
    Serial.printf("Temperatura no numérica: %s\n", payload.c_str());
    return false;
  }

  tempC = value;
  Serial.printf("Temperatura=%.2f C\n", tempC);
  return true;
}

void entrarDeepSleep(uint64_t tiempoSegundos) {
  resetWatchdog();
  Serial.println("\n--- Entrando en Deep Sleep ---");
  Serial.printf("Duración: %llu segundos (%.1f minutos)\n",
                tiempoSegundos, tiempoSegundos / 60.0);
  Serial.println("================================");
  Serial.flush();

  esp_sleep_enable_timer_wakeup(tiempoSegundos * 1000000ULL);
  esp_deep_sleep_start();
}
