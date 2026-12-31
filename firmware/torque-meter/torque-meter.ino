#define FIRMWARE_VERSION "1.0.0"

#include <HX711.h>           // by Rob Tillaart
#include <TM1637Display.h>   // by Avishay Orpaz
#include <EEPROM.h>

// Pins (XIAO ESP32-C3 GPIO numbers)
constexpr uint8_t PIN_HX711_DOUT = 9;
constexpr uint8_t PIN_HX711_SCK  = 10;
constexpr uint8_t PIN_TM1637_CLK = 2;
constexpr uint8_t PIN_TM1637_DIO = 3;

constexpr uint32_t SERIAL_BAUD            = 115200;
constexpr uint32_t USB_SETTLE_MS          = 500;    // let USB-CDC settle on ESP32-C3 before the banner
constexpr uint32_t HX711_READY_TIMEOUT_MS = 5000;   // give up and halt if the amplifier never answers

constexpr uint16_t EEPROM_SIZE     = 64;
constexpr uint16_t EEPROM_CAL_ADDR = 0;   // 4 bytes (float)

constexpr float    DEFAULT_CALIBRATION    = 1.0f;     // raw units until calibrated
constexpr uint8_t  READ_SAMPLES           = 3;        // averaged readings per measurement
constexpr uint8_t  MANUAL_TARE_SAMPLES    = 20;       // the user asked for a zero and waits for a good one
constexpr uint8_t  CALIBRATION_SAMPLES    = 20;       // the reference reading decides every later value
constexpr float    MAX_CALIBRATION_TORQUE = 999.9f;   // upper bound for calibration input, in whatever unit is used - above this the display cannot show the reading
constexpr uint32_t PRINT_INTERVAL_MS      = 200;      // a floor, not a rate: a measurement takes longer

constexpr uint8_t  DISPLAY_BRIGHTNESS    = 6;            // 0 (dimmest) to 7 (brightest)
constexpr uint16_t DISPLAY_BIT_DELAY_US  = 100;          // per TM1637 clock phase (library default); this wiring drops writes when much faster
constexpr int32_t  DISPLAY_MAX_VALUE     = 9999;         // 999.9 - four digits with one decimal
constexpr uint8_t  DISPLAY_DECIMAL_POINT = 0b00100000;   // dot between digits 2 and 3
constexpr uint8_t  DISPLAY_DASHES[]      = {SEG_G, SEG_G, SEG_G, SEG_G};   // shown while the HX711 does not answer

// Idle auto-tare: cancels the slow zero drift (mostly thermal) that otherwise
// makes an unloaded device creep away from zero and look broken.
constexpr float    AUTO_TARE_THRESHOLD = 1.0f;    // reading below this counts as "no load"
constexpr uint32_t AUTO_TARE_IDLE_MS   = 30000;   // how long it must stay there before re-taring
constexpr uint8_t  TARE_SAMPLES        = 5;       // averaged readings per unattended tare (startup and idle) - kept short so the pause is barely noticeable
constexpr float    AUTO_TARE_MAX_SHIFT = 1.0f;    // reject an idle tare that moves the zero by more than this - a load appeared mid-tare

HX711 scale;
TM1637Display display(PIN_TM1637_CLK, PIN_TM1637_DIO, DISPLAY_BIT_DELAY_US);
float calibrationFactor = DEFAULT_CALIBRATION;
int32_t lastDisplayVal = -1;   // skip redundant refreshes of an unchanged value
uint32_t lastPrintTime = 0;
uint32_t idleSince = 0;        // start of the current below-threshold stretch
bool hx711Lost = false;        // the last reading timed out (the library returns 0 then)

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(USB_SETTLE_MS);

  Serial.println("");
  Serial.println("Torque Meter v" FIRMWARE_VERSION);
  Serial.println("Copyright 2026 ZeroMass");

  display.setBrightness(DISPLAY_BRIGHTNESS);
  display.clear();

  EEPROM.begin(EEPROM_SIZE);

  scale.begin(PIN_HX711_DOUT, PIN_HX711_SCK);

  uint32_t waitStart = millis();
  while (!scale.is_ready() && millis() - waitStart < HX711_READY_TIMEOUT_MS) {
    delay(100);
  }
  if (!scale.is_ready()) {
    Serial.println("HX711 not found - check wiring");
    while (true) {
      delay(100);
    }
  }

  // Load calibration from EEPROM or use default
  EEPROM.get(EEPROM_CAL_ADDR, calibrationFactor);
  if (isnan(calibrationFactor) || isinf(calibrationFactor)) {
    calibrationFactor = DEFAULT_CALIBRATION;
    Serial.println("No calibration found - using raw units");
  } else {
    Serial.print("Loaded calibration: ");
    Serial.println(calibrationFactor, 4);
  }
  scale.set_scale(calibrationFactor);

  // Auto-tare on startup
  if (!tareChecked(TARE_SAMPLES)) {
    Serial.println("Startup tare failed - HX711 not responding");
  }
  idleSince = millis();

  Serial.println();
  Serial.println("Commands: 't' = tare, 'c' = calibrate");
  Serial.println("Output: torque in calibrated units");
  Serial.println();
}

void loop() {
  // Handle serial commands
  if (Serial.available()) {
    char cmd = Serial.read();
    // flush extra chars (newline etc.)
    while (Serial.available()) {
      Serial.read();
    }
    switch (cmd) {
      case 't':
        Serial.print("Taring...");
        Serial.println(tareChecked(MANUAL_TARE_SAMPLES) ? " done" : " failed - HX711 not responding");
        idleSince = millis();
        break;
      case 'c':
        runCalibration();
        idleSince = millis();
        break;
    }
  }

  // Read and update display as fast as possible
  float torque = scale.get_units(READ_SAMPLES);
  if (scale.getLastError() == HX711_READ_TIMEOUT) {
    // A timed-out read is 0 in the library, which would show as a huge value
    if (!hx711Lost) {
      hx711Lost = true;
      Serial.println("HX711 not responding - check wiring");
      display.setSegments(DISPLAY_DASHES);
      lastDisplayVal = -1;   // redraw the value once readings come back
    }
    return;
  }
  if (hx711Lost) {
    hx711Lost = false;
    Serial.println("HX711 responding again");
    idleSince = millis();
  }
  float absTorque = fabs(torque);
  int32_t displayVal = (int32_t)(absTorque * 10);
  if (displayVal > DISPLAY_MAX_VALUE) {
    displayVal = DISPLAY_MAX_VALUE;
  }
  if (displayVal != lastDisplayVal) {
    display.showNumberDecEx(displayVal, DISPLAY_DECIMAL_POINT);
    lastDisplayVal = displayVal;
  }

  // Re-tare after a long idle stretch to shed the zero drift
  if (absTorque >= AUTO_TARE_THRESHOLD) {
    idleSince = millis();
  } else if (millis() - idleSince >= AUTO_TARE_IDLE_MS) {
    autoTare();
    idleSince = millis();   // retry no sooner than one idle period, accepted or not
  }

  // Print to serial at a fixed interval
  uint32_t now = millis();
  if (now - lastPrintTime >= PRINT_INTERVAL_MS) {
    lastPrintTime = now;
    Serial.print("Torque: ");
    Serial.println(absTorque, 1);
  }
}

// Tare with `samples` readings. If the HX711 does not answer, the library would
// set the zero to 0 - keep the previous one instead.
bool tareChecked(uint8_t samples) {
  int32_t prevOffset = scale.get_offset();
  scale.tare(samples);
  if (scale.getLastError() == HX711_READ_TIMEOUT) {
    scale.set_offset(prevOffset);
    return false;
  }
  return true;
}

// Re-zero after an idle stretch, but back out if the new zero is far from the old
// one - that means a load appeared while the samples were being averaged, i.e.
// someone started using the meter exactly as the auto-tare began.
void autoTare() {
  int32_t prevOffset = scale.get_offset();
  if (!tareChecked(TARE_SAMPLES)) {
    Serial.println("Idle auto-tare cancelled - HX711 not responding");
    return;
  }
  float shift = fabs((float)(scale.get_offset() - prevOffset) / calibrationFactor);

  if (shift > AUTO_TARE_MAX_SHIFT) {
    scale.set_offset(prevOffset);
    Serial.print("Idle auto-tare cancelled - load changed by ");
    Serial.println(shift, 1);
    return;
  }

  Serial.println("Idle auto-tare done");
}

void runCalibration() {
  Serial.println();
  Serial.println("=== CALIBRATION ===");
  Serial.println("1. Apply a known torque to the sensor.");
  Serial.println("2. Enter the torque value in your units (g*cm, N*mm, oz*in - readings will follow).");
  Serial.println();

  // Wait for the known torque value
  Serial.print("Enter known torque: ");
  while (!Serial.available()) {
    delay(10);
  }
  float knownTorque = Serial.parseFloat();
  // flush remaining chars
  while (Serial.available()) {
    Serial.read();
  }

  if (knownTorque <= 0 || knownTorque > MAX_CALIBRATION_TORQUE) {
    Serial.println("Invalid torque. Calibration cancelled.");
    return;
  }

  Serial.print("Known torque: ");
  Serial.println(knownTorque, 1);

  // Raw average, independent of the current scale factor
  int32_t rawValue = scale.get_value(CALIBRATION_SAMPLES);
  if (scale.getLastError() == HX711_READ_TIMEOUT) {
    Serial.println("HX711 not responding - check wiring. Calibration cancelled.");
    return;
  }
  if (rawValue == 0) {
    Serial.println("Raw reading is zero - check wiring. Calibration cancelled.");
    return;
  }

  calibrationFactor = (float)rawValue / knownTorque;
  scale.set_scale(calibrationFactor);

  EEPROM.put(EEPROM_CAL_ADDR, calibrationFactor);
  EEPROM.commit();

  Serial.print("Calibration factor: ");
  Serial.println(calibrationFactor, 4);
  Serial.println("Calibration saved to EEPROM.");
  Serial.println("Calibration completed.");
  Serial.println();
}
