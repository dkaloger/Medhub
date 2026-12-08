// Slow toggle test for the ADS1292R breakout's level shifter. Needs no wiring changes.
//
// Every 5 s the ESP32 flips START, CS, SCK, MOSI and PWDN together between LOW and HIGH,
// slow enough to follow on a multimeter. Probe the pins of the level-shifter chip on the
// purple board: a pin whose voltage flips 0 V <-> 3.3 V in step is carrying a signal.
// If as many pins flip on the ADS side of the shifter as on the ESP32 side, the shifter
// passes signals and the fault is the ADS1292R itself.
//
// Wiring (ADS1292R breakout -> ESP32):
//   SCK P18, MISO P19, MOSI P23, CS P33, DRDY P27, START P25, PWDN/RESET P26, VDD 5V, GND GND

const int OUTPUTS[] = {25 /*START*/, 33 /*CS*/, 18 /*SCK*/, 23 /*MOSI*/, 26 /*PWDN*/};
const int PIN_DRDY = 27, PIN_MISO = 19;
const uint32_t HALF_PERIOD_MS = 5000;

void setup() {
  Serial.begin(115200);
  for (int p : OUTPUTS) pinMode(p, OUTPUT);
  pinMode(PIN_DRDY, INPUT);
  pinMode(PIN_MISO, INPUT);
  Serial.println("HOLDTEST: START, CS, SCK, MOSI, PWDN flip together every 5 s");
}

void loop() {
  static bool level = false;
  level = !level;
  for (int p : OUTPUTS) digitalWrite(p, level);
  Serial.printf("HOLDTEST outputs=%s  DRDY=%d MISO=%d\n", level ? "HIGH" : "LOW ", digitalRead(PIN_DRDY),
                digitalRead(PIN_MISO));
  delay(HALF_PERIOD_MS);
}
