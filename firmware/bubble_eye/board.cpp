#include "board.h"
#include <Wire.h>
#include <SD_MMC.h>
#define XPOWERS_CHIP_AXP2101
#include <XPowersLib.h>
#include "SensorQMI8658.hpp"
#include "SensorPCF85063.hpp"
#include "TouchDrvCSTXXX.hpp"

static XPowersPMU s_pmu;
static SensorQMI8658 s_imu;
static SensorPCF85063 s_rtc;
static TouchDrvCST92xx s_touch;
static bool s_okPmu, s_okImu, s_okRtc, s_okTouch, s_okExio, s_okSd;
static SemaphoreHandle_t s_i2c;          // one bus, several tasks
struct Lock { Lock() { xSemaphoreTakeRecursive(s_i2c, portMAX_DELAY); } ~Lock() { xSemaphoreGiveRecursive(s_i2c); } };

// ---- TCA9554 (0x20): reg 0 input, 1 output, 3 config (1 = input) ----
static const uint8_t EXIO = 0x20;
static uint8_t s_exOut = 0x00, s_exCfg = 0xFF;
static bool exWrite(uint8_t reg, uint8_t v) { Wire.beginTransmission(EXIO); Wire.write(reg); Wire.write(v); return Wire.endTransmission() == 0; }
static int exReadIn() { Wire.beginTransmission(EXIO); Wire.write(0); if (Wire.endTransmission(false) != 0) return -1; if (Wire.requestFrom(EXIO, (uint8_t)1) != 1) return -1; return Wire.read(); }

bool board::begin() {
  s_i2c = xSemaphoreCreateRecursiveMutex();
  Lock l;
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  s_okExio = exWrite(3, s_exCfg) && exWrite(1, s_exOut);
  s_okPmu = s_pmu.begin(Wire, AXP2101_SLAVE_ADDRESS, PIN_SDA, PIN_SCL);
  if (s_okPmu) {             // measurements only: the rails that power the board are left exactly as they boot
    s_pmu.enableTemperatureMeasure(); s_pmu.enableBattDetection(); s_pmu.enableVbusVoltageMeasure();
    s_pmu.enableBattVoltageMeasure(); s_pmu.enableSystemVoltageMeasure();
  }
  s_okImu = s_imu.begin(Wire, QMI8658_L_SLAVE_ADDRESS, PIN_SDA, PIN_SCL);
  if (s_okImu) {
    s_imu.configAccelerometer(SensorQMI8658::ACC_RANGE_4G, SensorQMI8658::ACC_ODR_1000Hz, SensorQMI8658::LPF_MODE_0);
    s_imu.configGyroscope(SensorQMI8658::GYR_RANGE_256DPS, SensorQMI8658::GYR_ODR_896_8Hz, SensorQMI8658::LPF_MODE_3);
    s_imu.enableAccelerometer(); s_imu.enableGyroscope();
  }
  s_okRtc = s_rtc.begin(Wire, PIN_SDA, PIN_SCL);
  pinMode(TP_RST, OUTPUT); digitalWrite(TP_RST, LOW); delay(20); digitalWrite(TP_RST, HIGH); delay(60);
  s_okTouch = s_touch.begin(Wire, 0x5A, PIN_SDA, PIN_SCL);
  if (s_okTouch) { s_touch.setMaxCoordinates(LCD_W, LCD_H); s_touch.setMirrorXY(true, true); }
  SD_MMC.setPins(SD_CLK, SD_CMD, SD_D0);
  s_okSd = SD_MMC.begin("/sdcard", true);
  return s_okPmu;
}

String board::status() {
  auto f = [](bool b) { return b ? "ok" : "missing"; };
  return String("pmu ") + f(s_okPmu) + ", imu " + f(s_okImu) + ", rtc " + f(s_okRtc) + ", touch " + f(s_okTouch) +
         ", io_expander " + f(s_okExio) + ", sd " + f(s_okSd);
}

// GPIO 16/17/18 are on the H2 header; 43/44 are UART0 on the header (the console here is native USB, so they are free).
// GPIO 0 (BOOT) is read-only: driving it low would put the chip in download mode on the next reset.
bool board::gpioAllowed(int pin, bool out) {
  switch (pin) { case 16: case 17: case 18: case 43: case 44: return true; case 0: return !out; default: return false; }
}
String board::gpioList() {
  return "GPIO16, GPIO17, GPIO18 (header H2 pins 8, 6, 7), GPIO43 (TX, H2 pin 5), GPIO44 (RX, H2 pin 4): input, output, PWM; "
         "GPIO17/18 and 16 are also ADC2 channels (adc_read works with Wi-Fi off only). GPIO0 = BOOT button, read-only. "
         "IO expander EXIO0-2: input/output (test pads); EXIO3-6 read-only chip interrupts.";
}

static bool s_pwm[49];
static SemaphoreHandle_t s_gpioMx = xSemaphoreCreateMutex();
struct GLock { GLock() { xSemaphoreTake(s_gpioMx, portMAX_DELAY); } ~GLock() { xSemaphoreGive(s_gpioMx); } };
static String deny(int pin) { return "GPIO" + String(pin) + " is not available. " + board::gpioList(); }
static void unPwm(int pin) { if (s_pwm[pin]) { ledcDetach(pin); s_pwm[pin] = false; } }

String board::gpioMode(int pin, const String &m) {
  if (!gpioAllowed(pin, m == "output")) return deny(pin);
  GLock g; unPwm(pin);
  pinMode(pin, m == "output" ? OUTPUT : m == "input_pullup" ? INPUT_PULLUP : m == "input_pulldown" ? INPUT_PULLDOWN : INPUT);
  return "";
}
String board::gpioWrite(int pin, int v) {
  if (!gpioAllowed(pin, true)) return deny(pin);
  GLock g; unPwm(pin); pinMode(pin, OUTPUT); digitalWrite(pin, v ? HIGH : LOW); return "";
}
String board::gpioRead(int pin, int *v) { if (!gpioAllowed(pin, false)) return deny(pin); *v = digitalRead(pin); return ""; }
String board::gpioPwm(int pin, float duty, int f) {
  if (!gpioAllowed(pin, true)) return deny(pin);
  duty = constrain(duty, 0.0f, 100.0f); f = constrain(f, 1, 40000000);
  GLock g; unPwm(pin);
  if (duty <= 0) { pinMode(pin, OUTPUT); digitalWrite(pin, LOW); return ""; }
  int bits = f > 20000 ? 8 : 12;
  if (!ledcAttach(pin, f, bits)) return "PWM setup failed at " + String(f) + " Hz.";
  s_pwm[pin] = true; ledcWrite(pin, (uint32_t)(duty / 100.0f * ((1 << bits) - 1)));
  return "";
}
String board::gpioAdc(int pin, int *mV) { if (!gpioAllowed(pin, false)) return deny(pin); GLock g; unPwm(pin); *mV = analogReadMilliVolts(pin); return ""; }

bool board::exioMode(int pin, bool out) {
  if (pin < 0 || pin > 2) return false;
  Lock l; if (out) s_exCfg &= ~(1 << pin); else s_exCfg |= (1 << pin);
  return exWrite(3, s_exCfg);
}
bool board::exioWrite(int pin, bool high) {
  if (pin < 0 || pin > 2 || (s_exCfg & (1 << pin))) return false;
  Lock l; if (high) s_exOut |= (1 << pin); else s_exOut &= ~(1 << pin);
  return exWrite(1, s_exOut);
}
int board::exioRead(int pin) { if (pin < 0 || pin > 7) return -1; Lock l; int v = exReadIn(); return v < 0 ? -1 : (v >> pin) & 1; }
bool board::pwrPressed() { return exioRead(4) == 1; }

String board::batteryJson() {
  if (!s_okPmu) return "{\"error\":\"PMU not found\"}";
  Lock l; char b[320];
  snprintf(b, sizeof b, "{\"battery_connected\":%s,\"percent\":%d,\"battery_mV\":%u,\"charging\":%s,\"usb_power\":%s,\"usb_mV\":%u,\"system_mV\":%u,\"pmu_temp_C\":%.1f}",
           s_pmu.isBatteryConnect() ? "true" : "false", s_pmu.isBatteryConnect() ? s_pmu.getBatteryPercent() : -1,
           s_pmu.getBattVoltage(), s_pmu.isCharging() ? "true" : "false", s_pmu.isVbusIn() ? "true" : "false",
           s_pmu.getVbusVoltage(), s_pmu.getSystemVoltage(), s_pmu.getTemperature());
  return b;
}
void board::powerOff() { Lock l; if (s_okPmu) s_pmu.shutdown(); }

bool board::imuRead(float a[3], float g[3], float *t) {
  if (!s_okImu) return false;
  Lock l;
  for (int i = 0; i < 20 && !s_imu.getDataReady(); i++) delay(2);
  bool ok = s_imu.getAccelerometer(a[0], a[1], a[2]);
  ok = s_imu.getGyroscope(g[0], g[1], g[2]) && ok;
  if (t) *t = s_imu.getTemperature_C();
  return ok;
}
bool board::rtcGet(struct tm *t) {
  if (!s_okRtc) return false; Lock l;
  RTC_DateTime d = s_rtc.getDateTime(); if (d.getYear() < 2024) return false;
  *t = d.toUnixTime(); return true;
}
bool board::rtcSet(const struct tm &t) {
  if (!s_okRtc) return false; Lock l;
  s_rtc.setDateTime(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec); return true;
}
bool board::sdReady() { return s_okSd; }
bool board::touched(int16_t *x, int16_t *y) {
  if (!s_okTouch) return false; Lock l;
  int16_t xs[2], ys[2];
  if (s_touch.getPoint(xs, ys, 1) > 0) { *x = xs[0]; *y = ys[0]; return true; }
  return false;
}
