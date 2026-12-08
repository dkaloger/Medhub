# Medhub

A bench viewer for the ADS1292R ECG / respiration board on an ESP32. It is a React Native
app for **Android, macOS and Windows** and connects to the board over **USB serial** or
**Bluetooth LE**.

> **Experimental bench tool, not a medical device.** Heart and breathing rates are
> estimates and are not diagnostic. Do not attach electrodes to a person while the board is
> powered from, or wired to, mains-connected equipment. Run it from a battery and use
> Bluetooth, or use a USB isolator.

The original Python/Tk viewer is preserved on the `archive` branch.

## Features

- **Live display:** ECG and respiration traces that redraw continuously.
  - **ECG filters:** Raw, Low-pass 40 Hz, and Monitor 0.5–40 Hz, plus an optional
    50 or 60 Hz mains notch.
  - **Respiration filters:** Raw, Low-pass 2 Hz, and Breathing 0.07–0.7 Hz.
  - **Filtering is causal and incremental:** each sample is filtered once, as it arrives.
  - **Virtual ECG paper:** a 1 mm / 5 mm grid at 12.5, 25 or 50 mm/s and 5, 10 or 20 mm/mV,
    in nominal millivolts.
- **Pause and look back:** pause, then drag a trace to scroll back through the last
  10 minutes.
- **Rate estimates:** heart rate (QRS detection over the last 15 s) and breathing rate
  (over the last 60 s).
  - **Honest failures:** each estimate reports why it has no value, e.g. "ADC clipped",
    "no clear beats", "too many missed breaths".
  - **No splicing:** an estimate never joins data across a dropout.
- **Rhythm and intervals** (experimental, not diagnostic):
  - **Median beat:** recent normal beats are averaged into one beat, and PR, QRS, QT and QTc
    (Bazett and Fridericia) are measured on it. The wave boundaries are drawn on the beat so
    you can check them, and values show "—" when a wave can't be measured reliably, for
    example when T and P waves merge at fast rates.
  - **Rhythm description:** rate (slow, normal or fast), regular or irregular, early beats,
    pauses, and whether a P wave precedes the QRS. Chaotic beat timing is flagged as a
    pattern that can occur with atrial fibrillation, using the RMSSD, Shannon-entropy and
    turning-point tests of Dash et al., 2009. The tool cannot diagnose it.
  - **Beat-to-beat variation (HRV):** SDNN, RMSSD, pNN50 and Poincaré SD1/SD2 from
    normal-to-normal beats over the last 2 minutes, with an RR-interval chart marking early
    and late beats.
- **Continuous logging:** every sample is written to disk, in 10-minute part files plus an
  `events.csv` of connections, dropouts and device messages.
- **Clips:** record up to 2-minute clips.
- **Review:** open any recording, including CSVs from the old Python viewer, scroll through
  it, and see the metrics at any point.
- **Dropout detection:** the firmware has no sample counter, so dropouts are inferred from
  arrival times and stored as gaps. Timestamps stay correct across unplugs and Bluetooth
  dropouts.

## Layout

```
src/core/      Platform-independent signal code (unit-tested)
  protocol.ts      Line parsing and framing (partial lines are never parsed)
  filters.ts       Butterworth / notch biquads, streaming FilterChain, filtfilt
  peaks.ts         find_peaks equivalent
  metrics.ts       Heart rate, breathing rate, electrode contact, ADC status
  ecgAnalysis.ts   Beat detection, rhythm, HRV, median beat and interval measurement
  acquisition.ts   Ring buffers, display filtering, gap detection
  recorder.ts      Continuous logger and clip writer
  recordingFile.ts CSV format and reader
src/session/   Live session state, demo source
src/native/    JS side of the native module (device link + recordings folder)
src/ui/        Screens and the SVG trace renderer
android/app/src/main/java/com/medhub/link/   Native module, Android (Kotlin)
macos/MedhubNative/                          Native module, macOS (Objective-C++)
windows/Medhub/MedhubNative.h                Native module, Windows (C++/WinRT)
docs/ble-protocol.md                         What BLE firmware has to send
firmware/medhub/                             ESP32 firmware: ADS1292R over USB and Bluetooth
firmware/diagnostic/, pinfinder/, holdtest/  Wiring test firmware for the bench board
tests/                                       Vitest suites (DSP checked against SciPy)
```

## Recordings

| Platform | Folder |
| --- | --- |
| macOS | `~/Documents/Medhub Recordings` |
| Windows | `Documents\Medhub Recordings` |
| Android | `Android/data/com.medhub/files/recordings` (reachable over USB file transfer) |

Each file has the columns `sample_index,time_s,ecg_counts,resp_counts`. A jump in
`sample_index` marks a dropout, and `resp_counts` is empty when the firmware doesn't send
respiration.

## Development

Requirements: Node 20+, then `npm install` (which also applies `patches/`).

```bash
npm test
```

```bash
npm run typecheck
```

### macOS

Needs Xcode and CocoaPods (`brew install cocoapods`).

```bash
cd macos && pod install && cd ..
```

```bash
npm run macos
```

### Android

Needs Android Studio, including the SDK and JDK 17. USB needs a phone or tablet with
USB-OTG and an OTG adapter; Bluetooth needs Android 8 or later with BLE.

```bash
npm run android
```

### Windows

Needs a Windows PC with Visual Studio 2022 and the React Native for Windows workloads; see
[the React Native for Windows dependencies](https://microsoft.github.io/react-native-windows/docs/rnw-dependencies).

```bash
npm run windows
```

## Connecting the board

- **USB:** plug in the ESP32 and choose **Connect…**. Known ESP32 USB bridges are listed
  first: CP210x, CH340/CH9102, FTDI, and native ESP32 USB.
- **Bluetooth LE:** the board advertises as **Medhub-ECG** (Nordic UART Service, see
  [docs/ble-protocol.md](docs/ble-protocol.md)). USB and Bluetooth stream at the same time.

## Firmware

`firmware/medhub/` streams ADS1292R ECG (CH2, gain 4) and respiration (CH1) at 250 samples/s,
with a 2.42 V reference, over USB serial (115200 baud) and Bluetooth LE. It needs the ESP32
Arduino core 4.x and [arduino-cli](https://arduino.github.io/arduino-cli/):

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 firmware/medhub
arduino-cli upload --fqbn esp32:esp32:esp32 -p /dev/cu.usbserial-0001 firmware/medhub
```

Wiring (ADS1292R breakout → ESP32): SCK P18, MISO P19, MOSI **P4**, CS P33, DRDY P27,
START P25, PWDN/RESET **P14**, VDD 5V, GND GND. MOSI and PWDN avoid P23 and P26, which are
broken on the bench board. The chip is started by command, so the START pin is optional.

If the chip does not answer, `firmware/diagnostic/` checks every line and reports what fails.
`firmware/pinfinder/` holds each ESP32 pin at (pin number ÷ 10) volts, so a multimeter
shows which pin any point connects to.
- **Simulated signal:** **Connect… → Use simulated signal** runs the UI without hardware.
  Simulated sessions are labelled and saved with a `simulated_` prefix.

## Verification status

| Platform | Built | Tested |
| --- | --- | --- |
| Shared TypeScript core | n/a | 63 unit tests (filters and peak picking match SciPy) |
| macOS | yes | UI, simulated stream, logging, review |
| Android | no (needs Android SDK) | not yet |
| Windows | no (needs a Windows PC) | not yet |

On macOS the USB and Bluetooth paths compiled but weren't exercised on hardware: the board
was unplugged and Bluetooth was off during testing. All native code follows the same module
contract in `src/native/NativeMedhub.ts`.
