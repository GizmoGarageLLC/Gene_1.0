#include "board.h"
#include <Wire.h>
#include <Preferences.h>
#include "sdcard.h"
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
  for (int i = 0; i < 5 && !s_okExio; i++) { if (i) delay(20); s_okExio = exWrite(3, s_exCfg) && exWrite(1, s_exOut); }   // first I2C after a reset can fail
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
  sd::begin();                                   // hot-plug SD (sdcard.cpp)
  return s_okPmu;
}

String board::status() {
  auto f = [](bool b) { return b ? "ok" : "missing"; };
  return String("pmu ") + f(s_okPmu) + ", imu " + f(s_okImu) + ", rtc " + f(s_okRtc) + ", touch " + f(s_okTouch) +
         ", io_expander " + f(s_okExio) + ", sd " + sd::state();
}

// GPIO 16/17/18 are on the H2 header; 43/44 are UART0 on the header (the console here is native USB, so they are free).
// GPIO 0 (BOOT) is read-only: driving it low would put the chip in download mode on the next reset.
bool board::gpioAllowed(int pin, bool out) {
  switch (pin) { case 16: case 17: case 18: case 43: case 44: return true; case 0: return !out; default: return false; }
}
String board::gpioList() {
  return "Your 8-pin 2.54 mm header (silkscreen, left to right): IO18, IO17, IO16, RXD (GPIO44), TXD (GPIO43), 3V3, GND, VBUS. "
         "GPIO18, GPIO17, GPIO16: digital in/out (internal pull-up/pull-down), PWM (LED dimming, buzzer tones, servo pulses), "
         "and analog in (ADC2 channels 7, 6, 5, about 0-3.1 V) - but ADC2 is shared with the Wi-Fi radio, so adc_read on them only works "
         "while Wi-Fi is off. GPIO44 (RXD) and GPIO43 (TXD): UART0's pins, free because your console runs over USB; usable as plain "
         "digital in/out and PWM too (no analog). Any of the five can carry I2C, UART or SPI from a Lua skill through the pin matrix. "
         "3V3 is the regulated 3.3 V rail (keep the total draw to roughly 200 mA); VBUS is the USB 5 V input (only live on USB or the "
         "power bank, about 500 mA available); GND is ground. "
         "IO expander (TCA9554): EXIO0, EXIO1, EXIO2 are free inputs/outputs on test pads (not the header), slow (I2C), fine for "
         "enables and LEDs; EXIO3 RTC alarm, EXIO4 the power key, EXIO5 the power chip's interrupt, EXIO6 the motion sensor's "
         "interrupt (all read-only). GPIO0 is the BOOT button (read-only). Everything else is taken: GPIO4-7, 12, 38, 39 the screen "
         "(QSPI), 11 and 40 touch, 14/15 the I2C bus to your chips, 8, 9, 10, 42, 45 audio (I2S), 46 the speaker amp, 1, 2, 3, 41 the "
         "SD card, 19/20 USB, 26-37 flash and PSRAM. gpio_pins shows each usable pin's live state and what's been wired to it; "
         "gpio_label records what someone connects.";
}

static String s_state[49];                 // what the tools last did with a pin
static Preferences s_pinPrefs;             // "genepins": "p<N>" -> what is wired to GPIO N
String board::gpioLabel(int pin, const String &what) {
  if (!gpioAllowed(pin, false) && !(pin >= 100 && pin <= 102)) return "That isn't one of the usable pins.";
  if (!s_pinPrefs.isKey("x")) { s_pinPrefs.begin("genepins", false); s_pinPrefs.putBool("x", true); }
  String k = "p" + String(pin);
  if (what.length()) s_pinPrefs.putString(k.c_str(), what); else s_pinPrefs.remove(k.c_str());
  return what.length() ? "Noted: " + what + (pin >= 100 ? " on EXIO" + String(pin - 100) : " on GPIO" + String(pin)) + "." : "Cleared.";
}
String board::gpioReport() {
  if (!s_pinPrefs.isKey("x")) { s_pinPrefs.begin("genepins", false); s_pinPrefs.putBool("x", true); }
  struct P { int pin; const char *where; } pins[] = {{18, "header 1"}, {17, "header 2"}, {16, "header 3"}, {44, "header 4 (RXD)"}, {43, "header 5 (TXD)"}};
  String o;
  for (auto &p : pins) {
    o += "GPIO" + String(p.pin) + " (" + p.where + "): " + (s_state[p.pin].length() ? s_state[p.pin] : String("untouched (input)")) +
         ", reads " + String(digitalRead(p.pin));
    String lab = s_pinPrefs.getString(("p" + String(p.pin)).c_str(), "");
    if (lab.length()) o += " - wired to: " + lab;
    o += "\n";
  }
  for (int e = 0; e < 3; e++) {
    int v = exioRead(e); String lab = s_pinPrefs.getString(("p" + String(100 + e)).c_str(), "");
    o += "EXIO" + String(e) + " (test pad): " + String((s_exCfg >> e) & 1 ? "input" : "output") + ", reads " + (v < 0 ? String("?") : String(v)) +
         (lab.length() ? " - wired to: " + lab : String("")) + "\n";
  }
  o += "GPIO0 (BOOT button): reads " + String(digitalRead(0)) + " (0 = pressed)\n";
  return o;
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
  s_state[pin] = m; return "";
}
String board::gpioWrite(int pin, int v) {
  if (!gpioAllowed(pin, true)) return deny(pin);
  GLock g; unPwm(pin); pinMode(pin, OUTPUT); digitalWrite(pin, v ? HIGH : LOW); s_state[pin] = v ? "output, driven HIGH" : "output, driven LOW"; return "";
}
String board::gpioRead(int pin, int *v) { if (!gpioAllowed(pin, false)) return deny(pin); *v = digitalRead(pin); return ""; }
String board::gpioPwm(int pin, float duty, int f) {
  if (!gpioAllowed(pin, true)) return deny(pin);
  duty = constrain(duty, 0.0f, 100.0f); f = constrain(f, 1, 40000000);
  GLock g; unPwm(pin);
  if (duty <= 0) { pinMode(pin, OUTPUT); digitalWrite(pin, LOW); s_state[pin] = "output, LOW (PWM off)"; return ""; }
  int bits = f > 20000 ? 8 : 12;
  if (!ledcAttach(pin, f, bits)) return "PWM setup failed at " + String(f) + " Hz.";
  s_pwm[pin] = true; ledcWrite(pin, (uint32_t)(duty / 100.0f * ((1 << bits) - 1)));
  s_state[pin] = "PWM " + String(duty, 1) + "% at " + String(f) + " Hz";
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
bool board::sdReady() { return sd::ready(); }
bool board::touched(int16_t *x, int16_t *y) {
  if (!s_okTouch) return false; Lock l;
  int16_t xs[2], ys[2];
  if (s_touch.getPoint(xs, ys, 1) > 0) { *x = xs[0]; *y = ys[0]; return true; }
  return false;
}
