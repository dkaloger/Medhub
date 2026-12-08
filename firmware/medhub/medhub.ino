// Medhub bench firmware: ADS1292R ECG + respiration, streamed over USB serial and Bluetooth LE.
//
// Experimental bench tool, not a medical device. Never attach electrodes to a person while
// the board is powered from, or wired to, mains-connected equipment.
//
// Output (identical on USB and Bluetooth), one line per sample at 250 samples/s:
//   ECG:<counts>\tRESP:<counts>\n      24-bit signed ADC counts; ECG on CH2, respiration on CH1
//   READY_... / ERROR_...               status lines
// USB: 115200 baud. Bluetooth: Nordic UART Service, advertised as "Medhub-ECG"
// (see docs/ble-protocol.md).
//
// Wiring (ADS1292R breakout -> ESP32). MOSI and PWDN avoid P23 and P26, whose connections on
// this ESP32 board are broken. START is started by command, so its pin is not needed.
//   SCK P18, MISO P19, MOSI P4, CS P33, DRDY P27, START P25, PWDN/RESET P14, VDD 5V, GND GND

#include <BLE.h>
#include <SPI.h>

// ---- Pins -----------------------------------------------------------------------------------
const int PIN_SCK = 18, PIN_MISO = 19, PIN_MOSI = 4, PIN_CS = 33;
const int PIN_DRDY = 27, PIN_START = 25, PIN_PWDN = 14;

// ---- ADS1292R -------------------------------------------------------------------------------
const uint8_t CMD_RESET = 0x06, CMD_START = 0x08, CMD_STOP = 0x0A;
const uint8_t CMD_RDATAC = 0x10, CMD_SDATAC = 0x11, CMD_RREG = 0x20, CMD_WREG = 0x40;
const uint8_t EXPECTED_ID = 0x73;

// Register values. The app's mV scaling assumes CONFIG2 (2.42 V reference) and CH2SET (gain 4).
struct Reg {
  uint8_t addr, value;
};
const Reg REGISTERS[] = {
    {0x01, 0x01},  // CONFIG1: continuous conversion, 250 samples/s
    {0x02, 0xA0},  // CONFIG2: reference buffer on, VREF 2.42 V, lead-off comparators off
    {0x03, 0x10},  // LOFF: defaults
    {0x04, 0x40},  // CH1SET: respiration channel, gain 4, normal input
    {0x05, 0x40},  // CH2SET: ECG channel, gain 4, normal input
    {0x06, 0x2C},  // RLD_SENS: right-leg drive on, driven from CH2
    {0x07, 0x00},  // LOFF_SENS: lead-off detection off
    {0x09, 0xF2},  // RESP1: respiration modulation and demodulation on, internal clock
    {0x0A, 0x03},  // RESP2: 32 kHz modulation, RLD reference from internal (AVDD+AVSS)/2
};

const uint32_t SPI_HZ = 1000000;
const SPISettings ADS_SPI(SPI_HZ, MSBFIRST, SPI_MODE1);

// ---- Bluetooth (Nordic UART Service, via the core's BLEStream) -----------------------------
const char *BLE_NAME = "Medhub-ECG";
const uint32_t BLE_FLUSH_MS = 20;

BLEStream ble;
char blePending[240];
size_t blePendingLength = 0;
uint32_t bleLastFlush = 0;

// ---- Sample hand-off from the reader task to the output loop --------------------------------
struct Sample {
  int32_t ecg, resp;
};
QueueHandle_t samples;
TaskHandle_t readerTask;
volatile uint32_t badFrames = 0;
volatile uint32_t droppedSamples = 0;
volatile uint32_t lastSampleMs = 0;
volatile bool streaming = false;

// ---- SPI helpers ----------------------------------------------------------------------------
// The ADS1292R needs about 4 of its 512 kHz clock cycles (~8 us) between command bytes.
void gap() { delayMicroseconds(10); }

void command(uint8_t op) {
  SPI.beginTransaction(ADS_SPI);
  digitalWrite(PIN_CS, LOW);
  gap();
  SPI.transfer(op);
  gap();
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  gap();
}

uint8_t readRegister(uint8_t addr) {
  SPI.beginTransaction(ADS_SPI);
  digitalWrite(PIN_CS, LOW);
  gap();
  SPI.transfer(CMD_RREG | addr);
  gap();
  SPI.transfer(0x00);
  gap();
  uint8_t value = SPI.transfer(0x00);
  gap();
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  gap();
  return value;
}

void writeRegister(uint8_t addr, uint8_t value) {
  SPI.beginTransaction(ADS_SPI);
  digitalWrite(PIN_CS, LOW);
  gap();
  SPI.transfer(CMD_WREG | addr);
  gap();
  SPI.transfer(0x00);
  gap();
  SPI.transfer(value);
  gap();
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  gap();
}

int32_t signExtend24(const uint8_t *b) {
  int32_t v = ((int32_t)b[0] << 16) | ((int32_t)b[1] << 8) | b[2];
  return (v & 0x800000) ? v - 0x1000000 : v;
}

// ---- Output: every line goes to USB and, when connected, Bluetooth --------------------------
// Lines are batched into notifications of up to 240 bytes, flushed at least every 20 ms.
void bleFlush() {
  if (blePendingLength && ble.isConnected()) ble.write(reinterpret_cast<uint8_t *>(blePending), blePendingLength);
  blePendingLength = 0;
  bleLastFlush = millis();
}

void sendLine(const char *line) {
  size_t length = strlen(line);
  Serial.write(line, length);
  if (!ble.isConnected()) return;
  if (blePendingLength + length > sizeof(blePending)) bleFlush();
  memcpy(blePending + blePendingLength, line, length);
  blePendingLength += length;
}

void status(const char *text) {
  char line[160];
  snprintf(line, sizeof(line), "%s\n", text);
  sendLine(line);
}

void bleBegin() {
  BLE.begin(BLE_NAME);
  BLE.setMTU(247);
  BTStatus result = ble.begin(BLE_NAME);  // advertises NUS and re-advertises after a disconnect
  if (!result) {
    char text[80];
    snprintf(text, sizeof(text), "ERROR_BLUETOOTH %s", result.toString());
    status(text);
  }
}

// ---- ADS1292R start-up ----------------------------------------------------------------------
bool startAds() {
  streaming = false;
  digitalWrite(PIN_START, LOW);
  digitalWrite(PIN_CS, HIGH);

  // Power up, wait for the internal oscillator and reference, then pulse reset.
  digitalWrite(PIN_PWDN, HIGH);
  delay(200);
  digitalWrite(PIN_PWDN, LOW);
  delay(2);
  digitalWrite(PIN_PWDN, HIGH);
  delay(100);

  command(CMD_SDATAC);  // the chip powers up streaming; stop that so registers can be read
  delay(2);

  uint8_t id = readRegister(0x00);
  if (id != EXPECTED_ID) {
    char text[64];
    snprintf(text, sizeof(text), "ERROR_ID expected=0x%02X received=0x%02X", EXPECTED_ID, id);
    status(text);
    return false;
  }

  for (const Reg &r : REGISTERS) writeRegister(r.addr, r.value);
  for (const Reg &r : REGISTERS) {
    uint8_t got = readRegister(r.addr);
    if (got != r.value) {
      char text[96];
      snprintf(text, sizeof(text), "ERROR_REG address=0x%02X expected=0x%02X received=0x%02X", r.addr, r.value,
               got);
      status(text);
      return false;
    }
  }

  command(CMD_RDATAC);
  delay(2);
  lastSampleMs = millis();
  streaming = true;
  command(CMD_START);  // started by command: the START pin is not wired through on this board
  status("READY_ECG_RESP: 250 samples/s over USB and Bluetooth (Medhub-ECG)");
  return true;
}

// ---- Sample reader: woken by DRDY, reads one 9-byte frame ------------------------------------
void IRAM_ATTR onDrdy() {
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(readerTask, &woken);
  if (woken) portYIELD_FROM_ISR();
}

void readerLoop(void *) {
  uint8_t frame[9];
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (!streaming) continue;
    SPI.beginTransaction(ADS_SPI);
    digitalWrite(PIN_CS, LOW);
    for (uint8_t &b : frame) b = SPI.transfer(0x00);
    digitalWrite(PIN_CS, HIGH);
    SPI.endTransaction();

    // Status word: the top nibble is always 1100 in a valid frame.
    if ((frame[0] & 0xF0) != 0xC0) {
      badFrames++;
      continue;
    }
    Sample s{signExtend24(frame + 6), signExtend24(frame + 3)};  // ECG = CH2, RESP = CH1
    lastSampleMs = millis();
    if (xQueueSend(samples, &s, 0) != pdTRUE) droppedSamples++;
  }
}

// ---- Arduino entry points -------------------------------------------------------------------
void setup() {
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  Serial.write('\n');  // end any boot-ROM noise so the first status line arrives intact

  pinMode(PIN_CS, OUTPUT);
  digitalWrite(PIN_CS, HIGH);
  pinMode(PIN_START, OUTPUT);
  digitalWrite(PIN_START, LOW);
  pinMode(PIN_PWDN, OUTPUT);
  pinMode(PIN_DRDY, INPUT_PULLUP);
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);

  samples = xQueueCreate(512, sizeof(Sample));
  xTaskCreatePinnedToCore(readerLoop, "ads-reader", 4096, nullptr, configMAX_PRIORITIES - 2, &readerTask, 1);
  attachInterrupt(digitalPinToInterrupt(PIN_DRDY), onDrdy, FALLING);

  bleBegin();
  while (!startAds()) delay(2000);  // keep reporting the fault so a late-connecting app sees it
}

void loop() {
  Sample s;
  char line[48];
  while (xQueueReceive(samples, &s, 0) == pdTRUE) {
    snprintf(line, sizeof(line), "ECG:%ld\tRESP:%ld\n", (long)s.ecg, (long)s.resp);
    sendLine(line);
  }
  if (millis() - bleLastFlush >= BLE_FLUSH_MS) bleFlush();

  static uint32_t lastReport = 0;
  if (millis() - lastReport >= 5000) {
    lastReport = millis();
    if (badFrames) {
      status("ERROR_BAD_FRAME");
      badFrames = 0;
    }
    if (droppedSamples) {
      char text[64];
      snprintf(text, sizeof(text), "ERROR_DROPPED_SAMPLES count=%lu", (unsigned long)droppedSamples);
      status(text);
      droppedSamples = 0;
    }
  }

  if (streaming && millis() - lastSampleMs > 2000) {
    status("ERROR_NO_SAMPLES_FOR_2_SECONDS");
    while (!startAds()) delay(2000);
  }
  delay(1);
}
