// Waveshare ESP32-S3-Touch-AMOLED-1.75: pins and the on-board chips (I2C bus 15/14).
// Pin numbers from waveshareteam/ESP32-S3-Touch-AMOLED-1.75 (HARDWARE_REFERENCE.md and the BSP header).
#pragma once
#include <Arduino.h>
#include <time.h>

#define PIN_SDA   15
#define PIN_SCL   14
#define LCD_CS    12
#define LCD_SCLK  38
#define LCD_D0    4
#define LCD_D1    5
#define LCD_D2    6
#define LCD_D3    7
#define LCD_RST   39
#define LCD_W     466
#define LCD_H     466
#define TP_INT    11
#define TP_RST    40
#define I2S_MCLK  42
#define I2S_BCLK  9
#define I2S_WS    45
#define I2S_DOUT  8     // to ES8311 (speaker)
#define I2S_DIN   10    // from ES7210 (mics)
#define PA_EN     46    // NS4150B speaker amp enable
#define SD_CLK    2
#define SD_CMD    1
#define SD_D0     3
#define SD_D3     41    // D3 / CS: held high so the card stays in SD mode (sdcard.cpp)
#define BOOT_BTN  0

namespace board {
  bool begin();                       // I2C chips, IO expander, SD. Each part may fail on its own; see status().
  String status();                    // one line per chip: ok / missing

  // GPIO that Gene may drive. Everything else is wired to flash, PSRAM, USB, the screen, audio or I2C.
  bool gpioAllowed(int pin, bool forOutput);
  String gpioList();                  // the pin map for Claude's prompt
  String gpioReport();                // live state of every usable pin + what's wired to it
  String gpioLabel(int pin, const String &what);   // remember what is connected to a pin ("" clears)
  // Shared by Claude's tools and Lua skills. Return "" on success, else why not.
  String gpioMode(int pin, const String &mode);      // input, input_pullup, input_pulldown, output
  String gpioWrite(int pin, int value);              // sets output mode if needed
  String gpioRead(int pin, int *value);
  String gpioPwm(int pin, float dutyPct, int freqHz);// duty 0 = off, pin low
  String gpioAdc(int pin, int *mV);

  // TCA9554 IO expander: EXIO0-2 are free, 3-6 are chip interrupts (read-only), 7 unused on this variant.
  bool exioMode(int pin, bool output);
  bool exioWrite(int pin, bool high);
  int  exioRead(int pin);             // -1 on error
  bool pwrPressed();                  // PWR key via EXIO4

  String batteryJson();               // AXP2101
  void   powerOff();

  bool imuRead(float acc[3], float gyr[3], float *tempC);   // QMI8658, acc in g, gyro in dps
  bool rtcGet(struct tm *t);          // PCF85063
  bool rtcSet(const struct tm &t);
  bool sdReady();
  bool touched(int16_t *x, int16_t *y);   // CST9217
}
