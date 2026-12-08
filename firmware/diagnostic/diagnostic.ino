// ADS1292R wiring diagnostic for the Medhub bench board. Needs no wiring changes.
// Prints a report over USB serial (115200) at start-up and every 15 s.
//
// Wiring (ADS1292R breakout -> ESP32):
//   SCK P18, MISO P19, MOSI P4, CS P33, DRDY P27, START P25, PWDN/RESET P14, VDD 5V, GND GND
//   (MOSI and PWDN moved off P23 and P26, whose connections on this ESP32 board are broken.)

#include <SPI.h>
#include "driver/gpio.h"

const int PIN_SCK = 18, PIN_MISO = 19, PIN_MOSI = 4, PIN_CS = 33;
const int PIN_DRDY = 27, PIN_START = 25, PIN_PWDN = 14;
const uint8_t EXPECTED_ID = 0x73;

// ADS1292R opcodes
const uint8_t CMD_RESET = 0x06, CMD_START = 0x08, CMD_STOP = 0x0A;
const uint8_t CMD_RDATAC = 0x10, CMD_SDATAC = 0x11, CMD_RREG = 0x20;

volatile uint32_t drdyFalls = 0;
void IRAM_ATTR onDrdy() { drdyFalls++; }

// What an undriven ESP32 input sees with its internal pull-up, then pull-down.
const char *probe(int pin) {
  gpio_reset_pin((gpio_num_t)pin);
  pinMode(pin, INPUT_PULLUP);
  delay(5);
  int up = digitalRead(pin);
  pinMode(pin, INPUT_PULLDOWN);
  delay(5);
  int down = digitalRead(pin);
  pinMode(pin, INPUT);
  if (up && !down) return "floating (nothing drives it)";
  if (!up && !down) return "held LOW by something";
  if (up && down) return "held HIGH by something";
  return "inconsistent";
}

// Drive a pin and read the pad back; a mismatch means it is shorted or overpowered.
void readback(const char *name, int pin) {
  gpio_reset_pin((gpio_num_t)pin);
  gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT_OUTPUT);
  gpio_set_level((gpio_num_t)pin, 1);
  delay(2);
  int hi = gpio_get_level((gpio_num_t)pin);
  gpio_set_level((gpio_num_t)pin, 0);
  delay(2);
  int lo = gpio_get_level((gpio_num_t)pin);
  Serial.printf("  %-6s P%-2d drive HIGH->reads %d, drive LOW->reads %d  %s\n", name, pin, hi, lo,
                (hi == 1 && lo == 0) ? "OK" : "FAULT (pin cannot change level: short or damaged)");
}

uint8_t xfer(uint8_t b) { return SPI.transfer(b); }

void command(uint8_t op) {
  digitalWrite(PIN_CS, LOW);
  delayMicroseconds(5);
  xfer(op);
  delayMicroseconds(10);
  digitalWrite(PIN_CS, HIGH);
  delayMicroseconds(10);
}

uint8_t readReg(uint8_t addr) {
  digitalWrite(PIN_CS, LOW);
  delayMicroseconds(5);
  xfer(CMD_RREG | addr);
  delayMicroseconds(5);
  xfer(0x00);
  delayMicroseconds(5);
  uint8_t v = xfer(0x00);
  delayMicroseconds(10);
  digitalWrite(PIN_CS, HIGH);
  delayMicroseconds(10);
  return v;
}

void report() {
  Serial.println();
  Serial.println("DIAG_BEGIN ==================================================");
  SPI.end();

  Serial.println("1) Pins left undriven (what the ADS side does to each line):");
  const struct { const char *n; int p; } lines[] = {
      {"PWDN", PIN_PWDN}, {"START", PIN_START}, {"CS", PIN_CS}, {"DRDY", PIN_DRDY},
      {"MISO", PIN_MISO}, {"SCK", PIN_SCK},     {"MOSI", PIN_MOSI}};
  for (auto &l : lines) Serial.printf("  %-6s P%-2d %s\n", l.n, l.p, probe(l.p));

  Serial.println("2) ESP32 driving each output line and reading it back:");
  readback("PWDN", PIN_PWDN);
  readback("START", PIN_START);
  readback("CS", PIN_CS);
  readback("SCK", PIN_SCK);
  readback("MOSI", PIN_MOSI);

  Serial.println("3) Power-up and reset of the ADS1292R:");
  pinMode(PIN_CS, OUTPUT);
  digitalWrite(PIN_CS, HIGH);
  pinMode(PIN_START, OUTPUT);
  digitalWrite(PIN_START, LOW);
  pinMode(PIN_DRDY, INPUT);
  pinMode(PIN_PWDN, OUTPUT);
  digitalWrite(PIN_PWDN, HIGH);
  delay(1000);
  digitalWrite(PIN_PWDN, LOW);  // reset pulse
  delay(1);
  digitalWrite(PIN_PWDN, HIGH);
  delay(100);
  Serial.printf("  PWDN pad now reads %d (expect 1)\n", digitalRead(PIN_PWDN));
  Serial.printf("  DRDY reads %d (expect 1 while stopped)\n", digitalRead(PIN_DRDY));

  Serial.println("4) Reading the chip ID (expect 0x73) several ways:");
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);
  const uint32_t speeds[] = {100000, 500000, 1000000};
  const uint8_t modes[] = {SPI_MODE1, SPI_MODE0};
  bool ok = false;
  for (uint8_t mode : modes) {
    for (uint32_t hz : speeds) {
      SPI.beginTransaction(SPISettings(hz, MSBFIRST, mode));
      command(CMD_SDATAC);
      delay(2);
      uint8_t id = readReg(0x00);
      SPI.endTransaction();
      Serial.printf("  mode %d, %7lu Hz: ID = 0x%02X %s\n", mode == SPI_MODE1 ? 1 : 0, (unsigned long)hz, id,
                    id == EXPECTED_ID ? "OK" : "");
      if (id == EXPECTED_ID) ok = true;
    }
  }

  SPI.beginTransaction(SPISettings(500000, MSBFIRST, SPI_MODE1));
  command(CMD_RESET);
  delay(10);
  command(CMD_SDATAC);
  delay(2);
  Serial.print("  after software RESET, registers 0x00-0x0B:");
  for (uint8_t r = 0; r < 12; r++) Serial.printf(" %02X", readReg(r));
  Serial.println();

  // Raw clocking with CS low and no command: shows whether MISO ever moves.
  digitalWrite(PIN_CS, LOW);
  Serial.print("  raw MISO bytes with CS low:");
  for (int i = 0; i < 6; i++) Serial.printf(" %02X", xfer(0xFF));
  digitalWrite(PIN_CS, HIGH);
  Serial.println();

  Serial.println("5) Conversions (DRDY pulses in 1 s, expect about 500):");
  command(CMD_RDATAC);
  drdyFalls = 0;
  attachInterrupt(digitalPinToInterrupt(PIN_DRDY), onDrdy, FALLING);
  digitalWrite(PIN_START, HIGH);
  delay(1000);
  digitalWrite(PIN_START, LOW);
  detachInterrupt(digitalPinToInterrupt(PIN_DRDY));
  command(CMD_SDATAC);
  Serial.printf("  DRDY pulses using the START pin: %lu\n", (unsigned long)drdyFalls);

  // Same again, started by the START command instead of the START pin.
  command(CMD_RDATAC);
  drdyFalls = 0;
  attachInterrupt(digitalPinToInterrupt(PIN_DRDY), onDrdy, FALLING);
  command(CMD_START);
  delay(1000);
  command(CMD_STOP);
  detachInterrupt(digitalPinToInterrupt(PIN_DRDY));
  command(CMD_SDATAC);
  Serial.printf("  DRDY pulses using the START command: %lu\n", (unsigned long)drdyFalls);
  SPI.endTransaction();

  Serial.printf("RESULT: %s\n", ok ? "ADS1292R ANSWERS" : "ADS1292R DOES NOT ANSWER");
  Serial.println("DIAG_END ====================================================");
}

void setup() {
  Serial.begin(115200);
  delay(300);
}

void loop() {
  report();
  delay(15000);
}
