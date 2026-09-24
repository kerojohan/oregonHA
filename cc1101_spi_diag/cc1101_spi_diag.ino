#include <Arduino.h>
#include <SPI.h>

static const int PIN_SETS[][4] = {
  {6, 5, 7, 10},
  {4, 5, 7, 10},
  {6, 2, 7, 10},
  {6, 3, 7, 10},
  {6, 8, 7, 10},
  {6, 9, 7, 10},
  {18, 19, 23, 5},
};
static int CC1101_SCK_GPIO = 6;
static int CC1101_MISO_GPIO = 5;
static int CC1101_MOSI_GPIO = 7;
static int CC1101_CSN_GPIO = 10;
static const uint32_t CC1101_SPI_HZ = 100000;

static const uint8_t CC1101_IOCFG0    = 0x02;
static const uint8_t CC1101_PKTCTRL0  = 0x08;
static const uint8_t CC1101_PARTNUM   = 0x30;
static const uint8_t CC1101_VERSION   = 0x31;
static const uint8_t CC1101_MARCSTATE = 0x35;

static const uint8_t CC1101_READ_SINGLE = 0x80;
static const uint8_t CC1101_READ_BURST  = 0xC0;
static const uint8_t CC1101_SRES = 0x30;

SPIClass g_spi;
SPISettings g_spiSettings(CC1101_SPI_HZ, MSBFIRST, SPI_MODE0);

struct SpiReadResult {
  bool ok;
  uint8_t status;
  uint8_t value;
};

static bool waitMisoLow(uint32_t timeoutUs = 2000) {
  const uint32_t start = micros();
  while (digitalRead(CC1101_MISO_GPIO) == HIGH) {
    if ((micros() - start) > timeoutUs) {
      return false;
    }
  }
  return true;
}

static bool selectChip() {
  digitalWrite(CC1101_CSN_GPIO, LOW);
  return waitMisoLow();
}

static void deselectChip() {
  digitalWrite(CC1101_CSN_GPIO, HIGH);
}

static bool resetCC1101() {
  deselectChip();
  delayMicroseconds(5);

  if (!selectChip()) {
    deselectChip();
    return false;
  }
  delayMicroseconds(10);
  deselectChip();
  delayMicroseconds(41);

  if (!selectChip()) {
    deselectChip();
    return false;
  }

  g_spi.beginTransaction(g_spiSettings);
  g_spi.transfer(CC1101_SRES);
  g_spi.endTransaction();

  const bool ready = waitMisoLow();
  deselectChip();
  return ready;
}

static SpiReadResult readStatusReg(uint8_t addr) {
  SpiReadResult result = { false, 0, 0 };
  if (!selectChip()) {
    deselectChip();
    return result;
  }

  g_spi.beginTransaction(g_spiSettings);
  result.status = g_spi.transfer(addr | CC1101_READ_BURST);
  result.value = g_spi.transfer(0x00);
  g_spi.endTransaction();
  deselectChip();

  result.ok = true;
  return result;
}

static SpiReadResult readConfigReg(uint8_t addr) {
  SpiReadResult result = { false, 0, 0 };
  if (!selectChip()) {
    deselectChip();
    return result;
  }

  g_spi.beginTransaction(g_spiSettings);
  result.status = g_spi.transfer(addr | CC1101_READ_SINGLE);
  result.value = g_spi.transfer(0x00);
  g_spi.endTransaction();
  deselectChip();

  result.ok = true;
  return result;
}

static bool writeConfigReg(uint8_t addr, uint8_t value, uint8_t &statusByte) {
  if (!selectChip()) {
    deselectChip();
    statusByte = 0;
    return false;
  }

  g_spi.beginTransaction(g_spiSettings);
  statusByte = g_spi.transfer(addr);
  g_spi.transfer(value);
  g_spi.endTransaction();
  deselectChip();
  return true;
}

static void printRegister(const char *name, uint8_t addr, bool statusReg) {
  const SpiReadResult result = statusReg ? readStatusReg(addr) : readConfigReg(addr);
  if (!result.ok) {
    Serial.printf("%s: SPI timeout\n", name);
    return;
  }
  Serial.printf("%s: status=0x%02X value=0x%02X\n", name, result.status, result.value);
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  Serial.println();
  Serial.println("================================");
  Serial.println("CC1101 SPI DIAG");
  Serial.println("================================");

  for (size_t i = 0; i < sizeof(PIN_SETS) / sizeof(PIN_SETS[0]); ++i) {
    CC1101_SCK_GPIO = PIN_SETS[i][0];
    CC1101_MISO_GPIO = PIN_SETS[i][1];
    CC1101_MOSI_GPIO = PIN_SETS[i][2];
    CC1101_CSN_GPIO = PIN_SETS[i][3];
    Serial.printf("\nPINSET SCK=%d MISO=%d MOSI=%d CSN=%d\n", CC1101_SCK_GPIO, CC1101_MISO_GPIO, CC1101_MOSI_GPIO, CC1101_CSN_GPIO);
    pinMode(CC1101_CSN_GPIO, OUTPUT);
    digitalWrite(CC1101_CSN_GPIO, HIGH);
    pinMode(CC1101_MISO_GPIO, INPUT_PULLUP);
    g_spi.end();
    g_spi.begin(CC1101_SCK_GPIO, CC1101_MISO_GPIO, CC1101_MOSI_GPIO, CC1101_CSN_GPIO);

    bool resetOk = resetCC1101();
    Serial.printf("reset: %s\n", resetOk ? "OK" : "FAIL");
    Serial.printf("spi_hz: %u\n", CC1101_SPI_HZ);

    printRegister("PARTNUM", CC1101_PARTNUM, true);
    printRegister("VERSION", CC1101_VERSION, true);
    printRegister("MARCSTATE", CC1101_MARCSTATE, true);
    printRegister("IOCFG0", CC1101_IOCFG0, false);

    uint8_t writeStatus = 0;
    const bool writeOk = writeConfigReg(CC1101_PKTCTRL0, 0x32, writeStatus);
    Serial.printf("WRITE PKTCTRL0=0x32: %s status=0x%02X\n", writeOk ? "OK" : "FAIL", writeStatus);
    printRegister("PKTCTRL0(after write)", CC1101_PKTCTRL0, false);
    delay(500);
  }
}

void loop() {
  delay(5000);
  Serial.println("diag alive");
}
