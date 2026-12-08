// Pin finder for the ESP32 bench board. Needs no wiring changes.
//
// Every usable output pin holds its own steady voltage: the pin number / 10.
//   P4 = 0.4 V, P13 = 1.3 V, P23 = 2.3 V, P26 = 2.6 V, P33 = 3.3 V ...
// Probe any point with a multimeter on DC volts (black probe on GND): the reading names
// the ESP32 pin it connects to. 0 V means it reaches no working output pin.
//
// P25 and P26 use the ESP32's DAC; the others use fast PWM that a multimeter averages.
// Not driven: P0 (BOOT button), P1/P3 (USB serial), P6-P11 (flash), P34/35/36/39 (input-only).

struct Out {
  uint8_t pin;
  enum { PWM, DAC, SIGMA } kind;
};

const Out OUTS[] = {
    {2, Out::SIGMA}, {4, Out::PWM},  {5, Out::PWM},  {12, Out::PWM}, {13, Out::PWM}, {14, Out::PWM},
    {15, Out::PWM},  {16, Out::PWM}, {17, Out::PWM}, {18, Out::PWM}, {19, Out::PWM}, {21, Out::PWM},
    {22, Out::PWM},  {23, Out::PWM}, {25, Out::DAC}, {26, Out::DAC}, {27, Out::PWM}, {32, Out::PWM},
    {33, Out::PWM},
};

const uint32_t PWM_HZ = 20000;
const uint8_t PWM_BITS = 10;
const float VDD = 3.3f;

bool ok[sizeof(OUTS) / sizeof(OUTS[0])];

float target(uint8_t pin) { return min(pin / 10.0f, VDD); }

void setup() {
  Serial.begin(115200);
  delay(300);
  for (size_t i = 0; i < sizeof(OUTS) / sizeof(OUTS[0]); i++) {
    const Out &o = OUTS[i];
    float frac = target(o.pin) / VDD;
    switch (o.kind) {
      case Out::DAC:
        dacWrite(o.pin, (uint8_t)lroundf(frac * 255));
        ok[i] = true;
        break;
      case Out::SIGMA:
        ok[i] = sigmaDeltaAttach(o.pin, 312500);
        if (ok[i]) sigmaDeltaWrite(o.pin, (uint8_t)lroundf(frac * 255));
        break;
      case Out::PWM:
        ok[i] = ledcAttach(o.pin, PWM_HZ, PWM_BITS);
        if (ok[i]) ledcWrite(o.pin, (uint32_t)lroundf(frac * ((1 << PWM_BITS) - 1)));
        break;
    }
  }
}

void loop() {
  Serial.println("PINFINDER: each pin holds (pin number / 10) volts");
  for (size_t i = 0; i < sizeof(OUTS) / sizeof(OUTS[0]); i++) {
    Serial.printf("  P%-2u -> %.1f V %s\n", OUTS[i].pin, target(OUTS[i].pin), ok[i] ? "" : "(NOT DRIVEN: setup failed)");
  }
  delay(10000);
}
