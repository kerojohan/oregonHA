/*
 * ESP32-C3 + Home Assistant + Oregon RF (oregonHA)
 *
 * Lee temperatura desde HA y la emite por RF (FS1000A).
 */

#include <WiFi.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <ArduinoOTA.h>
#include <WebServer.h>
#include <SPI.h>
#include "driver/rmt_tx.h"
#include "driver/gpio.h"
#include <time.h>
#include "config.h"

// -------------------- RTC Memory para persistencia --------------------
RTC_DATA_ATTR int bootCount = 0;
RTC_DATA_ATTR uint64_t nextTempEpoch = 0;
RTC_DATA_ATTR float lastTempC = NAN;
RTC_DATA_ATTR bool lastTempValid = false;

static bool g_timeOk = false;
static uint32_t g_tempPeriodSec = 0;
static WebServer g_diagServer(DIAGNOSTIC_SERVER_PORT);
static bool g_diagServerStarted = false;
static bool g_otaStarted = false;
static uint32_t g_wifiConnectCount = 0;
static uint32_t g_wifiFailureCount = 0;
static uint32_t g_haRequestCount = 0;
static uint32_t g_haSuccessCount = 0;
static uint32_t g_haFailureCount = 0;
static uint32_t g_rfTxCount = 0;
static uint32_t g_rfFailureCount = 0;
static int g_lastHaHttpCode = 0;
static int g_lastHaError = 0;
static uint32_t g_lastHaAttemptMs = 0;
static uint32_t g_lastHaSuccessMs = 0;
static uint32_t g_lastRfTxMs = 0;
static char g_lastHaResult[96] = "Nunca consultado";
static char g_lastRfResult[96] = "Nunca transmitido";

// -------------------- Prototipos --------------------
void conectarWiFi();
void sincronizarNTP();
uint32_t getTempPeriodSec();
uint64_t align_next_epoch(uint64_t now, uint32_t period_sec);
void esperarHastaEpoch(uint64_t targetEpoch);
bool obtenerTemperaturaHA(float &tempC);
bool initRFBackend();
void sendOregonFrame(float temp_c, uint8_t channel, uint8_t device_id, uint8_t nib7);
void entrarDeepSleep(uint64_t tiempoSegundos);
void iniciarOTA();
void ventanaOTA(uint32_t segundos);
void iniciarServidorDiagnostico();
void atenderServidorDiagnostico();
void actualizarEstadoHa(const char* resultado);
void actualizarEstadoRf(const char* resultado);
float getDebugTempC();

void setup() {
  Serial.begin(115200);
  delay(500);

  bootCount++;
  Serial.println();
  Serial.println("================================");
  Serial.println("ESP32-C3 OREGON HA TX");
  Serial.printf("Boot #%d\n", bootCount);
  Serial.println("================================");

  if (!initRFBackend()) {
    Serial.println("ERROR: No se pudo inicializar el backend RF");
    entrarDeepSleep(60);
  }

  uint64_t now = (uint64_t)time(nullptr);
  g_timeOk = (now > 1600000000ULL);

  // ---- Sincronizar Hora NTP solo si hace falta ----
  if (!g_timeOk) {
    conectarWiFi();
    if (OTA_ENABLED) {
      iniciarOTA();
      if (USE_DEEP_SLEEP && OTA_WINDOW_SEC > 0) {
        ventanaOTA(OTA_WINDOW_SEC);
      }
    }
    sincronizarNTP();
    now = (uint64_t)time(nullptr);
    g_timeOk = (now > 1600000000ULL);
    if (USE_DEEP_SLEEP) {
      WiFi.disconnect(true);
    }
  }

  g_tempPeriodSec = getTempPeriodSec();
  if (g_timeOk) {
    if (nextTempEpoch == 0) nextTempEpoch = align_next_epoch(now, g_tempPeriodSec);
    uint64_t tempPrepEpoch = (nextTempEpoch > TEMP_PREP_SEC) ? (nextTempEpoch - TEMP_PREP_SEC) : nextTempEpoch;

    // Despertar TEMP_PREP_SEC segundos antes del slot RF
    if (now < tempPrepEpoch) {
      uint64_t sleepSec = tempPrepEpoch - now;
      if (USE_DEEP_SLEEP) {
        Serial.printf("Sleep hasta T-Prep (%llu s)\n", sleepSec);
        entrarDeepSleep(sleepSec);
      } else {
        uint64_t delayMs = sleepSec * 1000ULL;
        if (delayMs > 60000ULL) delayMs = 60000ULL;
        delay((uint32_t)delayMs);
      }
    }
  }

  // ---- Conectar WiFi justo antes de leer HA ----
  conectarWiFi();
  if (OTA_ENABLED) {
    iniciarOTA();
  }

  // ---- Obtener temperatura desde Home Assistant ----
  float tempC = NAN;
  bool tempOk = obtenerTemperaturaHA(tempC);
  if (!tempOk) {
    if (lastTempValid) {
      tempC = lastTempC;
      Serial.println("HA: temperatura no disponible, usando última conocida");
    } else {
      tempC = 0.0f;
      Serial.println("HA: temperatura no disponible y sin histórico, usando 0.0");
    }
  }

  if (tempOk) {
    tempC = roundf(tempC * 10.0f) / 10.0f;
    lastTempC = tempC;
    lastTempValid = true;
  }

  now = (uint64_t)time(nullptr);
  if (g_timeOk && now < nextTempEpoch) {
    Serial.printf("Esperando a epoch %llu para enviar temperatura\n", nextTempEpoch);
    esperarHastaEpoch(nextTempEpoch);
  }

  Serial.println("\n--- Enviando Oregon ---");
  sendOregonFrame(tempC, OREGON_CHANNEL, OREGON_DEVICE_ID, OREGON_ROLLING_CODE);

  if (g_timeOk) {
    nextTempEpoch += g_tempPeriodSec;
  }

  if (USE_DEEP_SLEEP) {
    if (g_timeOk) {
      now = (uint64_t)time(nullptr);
      uint64_t nextWake = (nextTempEpoch > TEMP_PREP_SEC) ? (nextTempEpoch - TEMP_PREP_SEC) : nextTempEpoch;
      uint64_t sleepSec = (nextWake > now) ? (nextWake - now) : 1;
      Serial.printf("Sleep hasta epoch %llu (en %llu s)\n", nextWake, sleepSec);
      entrarDeepSleep(sleepSec);
    } else {
      entrarDeepSleep(g_tempPeriodSec);
    }
  } else {
    Serial.println("Deep sleep desactivado: modo continuo");
  }
}

void loop() {
  if (g_diagServerStarted) {
    atenderServidorDiagnostico();
  }

  if (USE_DEEP_SLEEP) {
    return;
  }

  static uint32_t lastTxMs = millis();
  const uint32_t nowMs = millis();
  const uint32_t txIntervalMs = g_tempPeriodSec * 1000UL;
  if ((uint32_t)(nowMs - lastTxMs) < txIntervalMs) {
    delay(20);
    return;
  }
  lastTxMs = nowMs;

  if (WiFi.status() != WL_CONNECTED) {
    conectarWiFi();
  }

  float tempC = NAN;
  const bool tempOk = obtenerTemperaturaHA(tempC);
  if (!tempOk) {
    tempC = lastTempValid ? lastTempC : 0.0f;
    Serial.printf("HA: usando temperatura %s conocida %.1f C\n",
                  lastTempValid ? "última" : "por defecto", tempC);
  } else {
    tempC = roundf(tempC * 10.0f) / 10.0f;
    lastTempC = tempC;
    lastTempValid = true;
  }

  Serial.printf("\n--- TX continuo (%lu ms) ---\n", (unsigned long)nowMs);
  Serial.printf("Temperatura enviada: %.1f C\n", tempC);
  sendOregonFrame(tempC, OREGON_CHANNEL, OREGON_DEVICE_ID, OREGON_ROLLING_CODE);
  delay(20);
}

// -------------------- Funciones --------------------
void iniciarOTA() {
  if (g_otaStarted) {
    return;
  }

  ArduinoOTA.setHostname(OTA_HOSTNAME);
  if (OTA_PASSWORD && strlen(OTA_PASSWORD) > 0) {
    ArduinoOTA.setPassword(OTA_PASSWORD);
  }

  ArduinoOTA
    .onStart([]() {
      Serial.println("OTA: inicio");
    })
    .onEnd([]() {
      Serial.println("OTA: fin");
    })
    .onProgress([](unsigned int progreso, unsigned int total) {
      uint8_t pct = (total > 0) ? (progreso * 100 / total) : 0;
      Serial.printf("OTA: %u%%\n", pct);
    })
    .onError([](ota_error_t error) {
      Serial.printf("OTA: error %u\n", (unsigned)error);
    });

  ArduinoOTA.begin();
  g_otaStarted = true;
  Serial.printf("OTA: listo (%s)\n", OTA_HOSTNAME);
}

void ventanaOTA(uint32_t segundos) {
  Serial.printf("OTA: ventana %u s\n", segundos);
  const uint32_t inicio = millis();
  while ((millis() - inicio) < (segundos * 1000UL)) {
    ArduinoOTA.handle();
    if (g_diagServerStarted) {
      g_diagServer.handleClient();
    }
    delay(10);
  }
}

void conectarWiFi() {
  Serial.println("\n--- Conectando WiFi ---");
  Serial.printf("SSID: %s\n", WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int intentos = 0;
  while (WiFi.status() != WL_CONNECTED && intentos < 30) {
    delay(500);
    Serial.print(".");
    intentos++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    g_wifiConnectCount++;
    Serial.println("\nWiFi conectado!");
    Serial.printf("IP: %s\n", WiFi.localIP().toString().c_str());
    Serial.printf("RSSI: %d dBm\n", WiFi.RSSI());
    if (DIAGNOSTIC_SERVER_ENABLED && !g_diagServerStarted) {
      iniciarServidorDiagnostico();
    }
  } else {
    g_wifiFailureCount++;
    Serial.println("\nERROR: No se pudo conectar a WiFi");
    Serial.println("Reintentando en 60 segundos...");
    entrarDeepSleep(60);
  }
}

void iniciarServidorDiagnostico() {
  g_diagServer.on("/", HTTP_GET, []() {
    String html;
    html.reserve(1800);
    html += "<!doctype html><html lang='es'><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>";
    html += "<title>oregonHA diagnóstico</title><style>body{font-family:system-ui;max-width:760px;margin:2rem auto;padding:0 1rem;background:#f4f6f8;color:#17202a}table{border-collapse:collapse;width:100%;background:white}td{padding:.55rem;border-bottom:1px solid #ddd}td:first-child{font-weight:600;width:45%}</style><h1>oregonHA</h1><table>";
    html += "<tr><td>IP</td><td>" + WiFi.localIP().toString() + "</td></tr>";
    html += "<tr><td>RSSI</td><td>" + String(WiFi.RSSI()) + " dBm</td></tr>";
    html += "<tr><td>Uptime</td><td>" + String(millis() / 1000) + " s</td></tr>";
    html += "<tr><td>Boot count</td><td>" + String(bootCount) + "</td></tr>";
    html += "<tr><td>Última temperatura válida</td><td>" + String(lastTempValid ? String(lastTempC, 1) + " °C" : String("No disponible")) + "</td></tr>";
    html += "<tr><td>Último resultado HA</td><td>" + String(g_lastHaResult) + "</td></tr>";
    html += "<tr><td>HA solicitudes/éxitos/fallos</td><td>" + String(g_haRequestCount) + " / " + String(g_haSuccessCount) + " / " + String(g_haFailureCount) + "</td></tr>";
    html += "<tr><td>Último HTTP HA</td><td>" + String(g_lastHaHttpCode) + "</td></tr>";
    html += "<tr><td>Último resultado RF</td><td>" + String(g_lastRfResult) + "</td></tr>";
    html += "<tr><td>RF transmisiones/fallos</td><td>" + String(g_rfTxCount) + " / " + String(g_rfFailureCount) + "</td></tr>";
    html += "<tr><td>OTA</td><td>" + String(g_otaStarted ? "Activa" : "Inactiva") + "</td></tr>";
    html += "</table><p>Actualización automática: <a href='/'>recargar</a></p></html>";
    g_diagServer.send(200, "text/html; charset=utf-8", html);
  });
  g_diagServer.onNotFound([]() {
    g_diagServer.send(404, "text/plain; charset=utf-8", "404 - Usa /");
  });
  g_diagServer.begin();
  g_diagServerStarted = true;
  Serial.printf("Diagnóstico web: http://%s:%u/\n", WiFi.localIP().toString().c_str(), DIAGNOSTIC_SERVER_PORT);
}

void atenderServidorDiagnostico() {
  g_diagServer.handleClient();
  if (g_otaStarted) {
    ArduinoOTA.handle();
  }
}

void actualizarEstadoHa(const char* resultado) {
  strncpy(g_lastHaResult, resultado, sizeof(g_lastHaResult) - 1);
  g_lastHaResult[sizeof(g_lastHaResult) - 1] = '\0';
}

void actualizarEstadoRf(const char* resultado) {
  strncpy(g_lastRfResult, resultado, sizeof(g_lastRfResult) - 1);
  g_lastRfResult[sizeof(g_lastRfResult) - 1] = '\0';
}

void sincronizarNTP() {
  Serial.println("\n--- Sincronizando hora NTP ---");
  configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER);

  struct tm timeinfo;
  int intentos = 0;
  while (!getLocalTime(&timeinfo) && intentos < 10) {
    Serial.print(".");
    delay(500);
    intentos++;
  }

  if (intentos < 10) {
    char timeString[64];
    strftime(timeString, sizeof(timeString), "%A, %B %d %Y %H:%M:%S", &timeinfo);
    Serial.println("\nHora sincronizada: " + String(timeString));
  } else {
    Serial.println("\nERROR: No se pudo obtener la hora NTP");
  }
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
      delay(200);
    } else {
      delay(10);
    }
  }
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

static uint16_t calc_R12(float temp_c) {
  int e, d;
  temp_to_e_d(temp_c, e, d);

  if (e < M_MIN_E) e = M_MIN_E;
  if (e > M_MAX_E) e = M_MAX_E;
  if (d < 0)       d = 0;
  if (d > 9)       d = 9;

  uint16_t P = P_TABLE[d];
  uint16_t M = M_TABLE[e - M_MIN_E];
  return (P ^ M) & 0x0FFF;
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

  uint16_t r12 = calc_R12(temp_c);
  msg[3] = (uint8_t)((msg[3] & 0xF0) | ((r12 >> 8) & 0x0F));
  msg[7] = (uint8_t)(r12 & 0xFF);

  msg[6] = calc_os21_checksum(msg);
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
    if (!m_txChan || !m_copyEncoder || !bitstream || bitlen <= 0) return false;

    rmt_symbol_word_t items[512];
    if (bitlen > (int)(sizeof(items) / sizeof(items[0]))) return false;

    for (int i = 0; i < bitlen; ++i) {
      if (bitstream[i]) {
        items[i].level0 = 1;
        items[i].duration0 = timing.high_us;
        items[i].level1 = 0;
        items[i].duration1 = timing.low_us;
      } else {
        items[i].level0 = 0;
        items[i].duration0 = timing.low_us;
        items[i].level1 = 1;
        items[i].duration1 = timing.high_us;
      }
    }

    delayMicroseconds(timing.gap_us);
    for (uint8_t i = 0; i < timing.repeats; ++i) {
      if (!beforeBurst()) return false;
      rmt_transmit_config_t tx_cfg = {
        .loop_count = 0
      };
      if (rmt_transmit(m_txChan, m_copyEncoder, items, bitlen * sizeof(rmt_symbol_word_t), &tx_cfg) != ESP_OK) {
        afterBurst();
        return false;
      }
      if (rmt_tx_wait_all_done(m_txChan, -1) != ESP_OK) {
        afterBurst();
        return false;
      }
      if (!afterBurst()) return false;
      if (i + 1 < timing.repeats) delayMicroseconds(timing.gap_us);
    }
    return true;
  }

protected:
  virtual bool beforeBurst() { return true; }
  virtual bool afterBurst() { return true; }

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
static const uint8_t CC1101_PATABLE  = 0x3E;

static const uint8_t CC1101_WRITE_BURST = 0x40;
static const uint8_t CC1101_READ_SINGLE = 0x80;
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
    delay(2);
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
  bool beforeBurst() override {
    if (!strobe(CC1101_SIDLE)) return false;
    if (!strobe(CC1101_SFTX)) return false;
    if (!strobe(CC1101_STX)) return false;
    delayMicroseconds(150);
    return true;
  }

  bool afterBurst() override {
    return strobe(CC1101_SIDLE);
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
    if (!select()) {
      Serial.printf("CC1101: timeout SPI read reg 0x%02X\n", addr);
      deselect();
      return 0;
    }
    m_spi.beginTransaction(m_spiSettings);
    m_spi.transfer(addr | CC1101_READ_SINGLE);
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
    writeReg(CC1101_IOCFG0, 0x2E);
    writeReg(CC1101_FIFOTHR, 0x47);
    writeReg(CC1101_PKTLEN, 0xFF);
    writeReg(CC1101_PKTCTRL1, 0x00);
    writeReg(CC1101_PKTCTRL0, 0x30);
    writeReg(CC1101_FSCTRL1, 0x06);
    writeReg(CC1101_FSCTRL0, 0x00);

    // 433.92 MHz @ 26 MHz crystal -> FREQ = 0x10B071
    writeReg(CC1101_FREQ2, 0x10);
    writeReg(CC1101_FREQ1, 0xB0);
    writeReg(CC1101_FREQ0, 0x71);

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

  Serial.print(F("Temp: "));
  Serial.print(temp_c, 1);
  Serial.print(F("°C, CH: "));
  Serial.print(channel);
  Serial.print(F(", House: "));
  Serial.println(device_id);
  Serial.printf("OREGON raw: %s\n", raw_hex);

  uint8_t bits[512];
  int bitlen = 0;
  build_raw_ook_bits(raw_hex, bits, bitlen);

  const RFTiming timing = { OREGON_HIGH_US, OREGON_LOW_US, OREGON_GAP_US, 2 };

  g_rfTxCount++;
  g_lastRfTxMs = millis();
  if (!g_rf || !g_rf->transmitBits(bits, bitlen, timing)) {
    g_rfFailureCount++;
    strncpy(g_lastRfResult, "Fallo en transmisión RF", sizeof(g_lastRfResult) - 1);
    g_lastRfResult[sizeof(g_lastRfResult) - 1] = '\0';
    Serial.println("ERROR: fallo en transmisión RF");
  } else {
    strncpy(g_lastRfResult, "Transmisión correcta", sizeof(g_lastRfResult) - 1);
    g_lastRfResult[sizeof(g_lastRfResult) - 1] = '\0';
  }
}

bool obtenerTemperaturaHA(float &tempC) {
  g_haRequestCount++;
  g_lastHaAttemptMs = millis();
  g_lastHaHttpCode = 0;
  g_lastHaError = 0;
  if (WiFi.status() != WL_CONNECTED) {
    g_haFailureCount++;
    g_lastHaError = -1;
    strncpy(g_lastHaResult, "WiFi no conectado", sizeof(g_lastHaResult) - 1);
    g_lastHaResult[sizeof(g_lastHaResult) - 1] = '\0';
    Serial.println("HA: WiFi no conectado");
    return false;
  }

  if (!HA_TOKEN || strlen(HA_TOKEN) == 0 || !HA_TEMP_ENTITY_ID || strlen(HA_TEMP_ENTITY_ID) == 0) {
    g_haFailureCount++;
    g_lastHaError = -2;
    strncpy(g_lastHaResult, "Token o entity_id no configurado", sizeof(g_lastHaResult) - 1);
    g_lastHaResult[sizeof(g_lastHaResult) - 1] = '\0';
    Serial.println("HA: Token o entity_id no configurado");
    return false;
  }

  String url = String(HA_URL) + "/api/states/" + HA_TEMP_ENTITY_ID;
  Serial.printf("\n--- Leyendo temperatura HA ---\nGET %s\n", url.c_str());

  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(3000);
  http.begin(url);
  http.addHeader("Authorization", String("Bearer ") + HA_TOKEN);
  http.addHeader("Content-Type", "application/json");

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    g_haFailureCount++;
    g_lastHaHttpCode = code;
    g_lastHaError = code;
    snprintf(g_lastHaResult, sizeof(g_lastHaResult), "HTTP %d", code);
    Serial.printf("HA HTTP error: %d\n", code);
    http.end();
    return false;
  }

  String payload = http.getString();
  http.end();

  StaticJsonDocument<512> doc;
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    g_haFailureCount++;
    g_lastHaError = -3;
    snprintf(g_lastHaResult, sizeof(g_lastHaResult), "JSON: %s", err.c_str());
    Serial.printf("HA JSON error: %s\n", err.c_str());
    return false;
  }

  const char* state = doc["state"];
  if (!state) {
    g_haFailureCount++;
    g_lastHaError = -4;
    strncpy(g_lastHaResult, "State vacío", sizeof(g_lastHaResult) - 1);
    g_lastHaResult[sizeof(g_lastHaResult) - 1] = '\0';
    Serial.println("HA: state vacío");
    return false;
  }
  if (!strcmp(state, "unknown") || !strcmp(state, "unavailable")) {
    g_haFailureCount++;
    g_lastHaError = -5;
    snprintf(g_lastHaResult, sizeof(g_lastHaResult), "State %s", state);
    Serial.printf("HA: state=%s\n", state);
    return false;
  }

  char* endPtr = nullptr;
  float value = strtof(state, &endPtr);
  if (endPtr == state || *endPtr != '\0' || !isfinite(value)) {
    g_haFailureCount++;
    g_lastHaError = -6;
    snprintf(g_lastHaResult, sizeof(g_lastHaResult), "State no numérico: %s", state);
    Serial.printf("HA: state no numérico: %s\n", state);
    return false;
  }

  tempC = value;
  g_haSuccessCount++;
  g_lastHaSuccessMs = millis();
  g_lastHaHttpCode = HTTP_CODE_OK;
  g_lastHaError = 0;
  strncpy(g_lastHaResult, "Lectura correcta", sizeof(g_lastHaResult) - 1);
  g_lastHaResult[sizeof(g_lastHaResult) - 1] = '\0';
  Serial.printf("HA: temperatura=%.2f C\n", tempC);
  return true;
}

void entrarDeepSleep(uint64_t tiempoSegundos) {
  Serial.println("\n--- Entrando en Deep Sleep ---");
  Serial.printf("Duración: %llu segundos (%.1f minutos)\n",
                tiempoSegundos, tiempoSegundos / 60.0);
  Serial.println("================================");
  Serial.flush();

  esp_sleep_enable_timer_wakeup(tiempoSegundos * 1000000ULL);
  esp_deep_sleep_start();
}

float getDebugTempC() {
  if (CONTINUOUS_REUSE_LAST_TEMP && lastTempValid) {
    return lastTempC;
  }

  const float fallbackTempC = 21.5f;
  return fallbackTempC;
}
