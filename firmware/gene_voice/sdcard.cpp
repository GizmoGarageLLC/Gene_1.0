// Gene's SD card: SdFat (FAT16, FAT32 and exFAT) on top of ESP-IDF's SDMMC driver in 1-bit mode.
// The Arduino core's own FAT driver is built without exFAT, so it isn't used here. Never formats a card.
// build_opt.h sets USE_BLOCK_DEVICE_INTERFACE=1 so SdFat reads through SdmmcDev below.
#include "sdcard.h"
#include "board.h"
#include <SdFat.h>
#include <esp_log.h>
#include <mbedtls/base64.h>
#include <driver/sdmmc_host.h>
#include <sdmmc_cmd.h>
#include <vector>

// ---------------------------------------------------------------- block device: the card through IDF's sdmmc driver
class SdmmcDev : public FsBlockDeviceInterface {
 public:
  sdmmc_card_t card{}; bool up = false;
  bool begin() {
    end();
    // D3/CS is wired to GPIO41 (Waveshare HARDWARE_REFERENCE.md). A card that sees D3 low at power-up drops into
    // SPI mode and ignores SD commands, so hold it high; 1-bit SD mode doesn't otherwise use the line.
    pinMode(SD_D3, OUTPUT); digitalWrite(SD_D3, HIGH); delay(2);
    sdmmc_host_t host = SDMMC_HOST_DEFAULT(); host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1; slot.clk = (gpio_num_t)SD_CLK; slot.cmd = (gpio_num_t)SD_CMD; slot.d0 = (gpio_num_t)SD_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    if (sdmmc_host_init() != ESP_OK) return false;
    if (sdmmc_host_init_slot(host.slot, &slot) != ESP_OK || sdmmc_card_init(&host, &card) != ESP_OK) { sdmmc_host_deinit(); return false; }
    up = true; return true;
  }
  void end() override { if (up) { sdmmc_host_deinit(); up = false; } }
  bool present() { return up && sdmmc_get_status(&card) == ESP_OK; }
  uint64_t bytes() { return (uint64_t)card.csd.capacity * card.csd.sector_size; }
  bool isBusy() override { return false; }
  bool readSector(uint32_t s, uint8_t *d) override { return sdmmc_read_sectors(&card, d, s, 1) == ESP_OK; }
  bool readSectors(uint32_t s, uint8_t *d, size_t n) override { return sdmmc_read_sectors(&card, d, s, n) == ESP_OK; }
  bool writeSector(uint32_t s, const uint8_t *d) override { return sdmmc_write_sectors(&card, d, s, 1) == ESP_OK; }
  bool writeSectors(uint32_t s, const uint8_t *d, size_t n) override { return sdmmc_write_sectors(&card, d, s, n) == ESP_OK; }
  uint32_t sectorCount() override { return card.csd.capacity; }
  bool syncDevice() override { return true; }
};

static SdmmcDev s_dev;
static FsVolume s_vol;
static SemaphoreHandle_t s_mx;
static volatile bool s_mounted;
static volatile int s_event;                 // +1 inserted, -1 removed, read by poll()
static volatile int s_probe;                 // 1: a card answers but has no FAT/exFAT file system on it
static uint32_t s_lastTry;

struct Lock { Lock() { xSemaphoreTakeRecursive(s_mx, portMAX_DELAY); } ~Lock() { xSemaphoreGiveRecursive(s_mx); } };

static String norm(String p) {
  p.trim(); p.replace("\\", "/");
  if (!p.startsWith("/")) p = "/" + p;
  while (p.indexOf("//") >= 0) p.replace("//", "/");
  while (p.length() > 1 && p.endsWith("/")) p.remove(p.length() - 1);
  return p;
}
static String parentOf(const String &p) { int i = p.lastIndexOf('/'); return i <= 0 ? String("/") : p.substring(0, i); }
static String human(uint64_t b) {
  char s[32];
  if (b >= 1ULL << 30) snprintf(s, sizeof s, "%.2f GB", b / 1073741824.0);
  else if (b >= 1 << 20) snprintf(s, sizeof s, "%.1f MB", b / 1048576.0);
  else if (b >= 1024) snprintf(s, sizeof s, "%.1f KB", b / 1024.0);
  else snprintf(s, sizeof s, "%u B", (unsigned)b);
  return s;
}
static String nameOf(FsFile &f) { char n[256]; n[0] = 0; f.getName(n, sizeof n); return n; }

// mount / unmount; caller holds the lock
static bool tryMount() {
  s_lastTry = millis();
  if (!s_dev.begin()) { s_probe = 0; return false; }
  if (s_vol.begin(&s_dev)) { s_mounted = true; s_probe = 0; return true; }
  if (!s_probe) Serial.printf("[sd] a %s card is in, but it has no FAT32 or exFAT file system I can read\n", human(s_dev.bytes()).c_str());
  s_probe = 1; s_dev.end();
  return false;
}
static void unmount() { s_vol.end(); s_dev.end(); s_mounted = false; }

static void watchTask(void *) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(3000));
    Lock l;
    if (s_mounted) { if (!s_dev.present()) { unmount(); s_event = -1; } }
    else if (millis() - s_lastTry > 2500 && tryMount()) s_event = 1;
  }
}

void sd::begin() {
  s_mx = xSemaphoreCreateRecursiveMutex();
  for (auto t : {"sdmmc_common", "sdmmc_req", "sdmmc_sd", "sdmmc_init", "sdmmc_periph", "sdmmc_cmd"}) esp_log_level_set(t, ESP_LOG_NONE);
  { Lock l; tryMount(); }
  xTaskCreatePinnedToCore(watchTask, "sdwatch", 6144, nullptr, 1, nullptr, 0);
}
int sd::poll() { int e = s_event; s_event = 0; return e; }
bool sd::ready() {
  Lock l;
  if (!s_mounted && millis() - s_lastTry > 1500) tryMount();
  return s_mounted;
}
const char *sd::state() { return ready() ? "ok" : s_probe ? "unreadable (no FAT32/exFAT)" : "none"; }

static String whyNot() {
  if (s_probe) return "There's a card in the slot, but it has no FAT32 or exFAT file system I can read (maybe NTFS, or not formatted). Reformatting would erase it, so that's the user's call.";
  return "No SD card in the slot.";
}
#define NEED_CARD() if (!ready()) return whyNot()

static bool isDir(const String &p) { if (p == "/") return true; FsFile f; if (!f.open(&s_vol, p.c_str(), O_RDONLY)) return false; bool d = f.isDir(); f.close(); return d; }
static bool mkdirs(const String &p) { return p == "/" || s_vol.exists(p.c_str()) || s_vol.mkdir(p.c_str(), true); }

String sd::info() {
  NEED_CARD();
  Lock l;
  const char *fs = s_vol.fatType() == FAT_TYPE_EXFAT ? "exFAT" : s_vol.fatType() == 32 ? "FAT32" : s_vol.fatType() == 16 ? "FAT16" : "FAT";
  uint64_t clus = (uint64_t)s_vol.bytesPerCluster();
  uint64_t tot = (uint64_t)s_vol.clusterCount() * clus;
  int32_t freeC = s_vol.freeClusterCount();
  String r = String("Card ") + human(s_dev.bytes()) + ", " + fs + ". Space " + human(tot);
  if (freeC >= 0) r += ", used " + human(tot - (uint64_t)freeC * clus) + ", free " + human((uint64_t)freeC * clus);
  return r + ".";
}

String sd::list(const String &path0, bool recursive, int maxEntries) {
  NEED_CARD();
  Lock l; String root = norm(path0), out; int n = 0; bool more = false;
  if (!s_vol.exists(root.c_str()) && root != "/") return "No such folder: " + root;
  if (!isDir(root)) { FsFile f; f.open(&s_vol, root.c_str(), O_RDONLY); String r = root + " is a file (" + human(f.fileSize()) + ")."; f.close(); return r; }
  std::function<void(const String &, int)> walk = [&](const String &dir, int depth) {
    FsFile d; if (!d.open(&s_vol, dir.c_str(), O_RDONLY)) return;
    FsFile f;
    while (f.openNext(&d, O_RDONLY)) {
      if (n >= maxEntries) { more = true; f.close(); break; }
      String full = norm(dir + "/" + nameOf(f)); bool dirp = f.isDir(); uint64_t sz = f.fileSize(); f.close();
      out += (dirp ? "[dir] " : "") + full + (dirp ? "" : " (" + human(sz) + ")") + "\n"; n++;
      if (dirp && recursive && depth < 8) walk(full, depth + 1);
    }
    d.close();
  };
  walk(root, 0);
  if (!out.length()) return root + " is empty.";
  if (more) out += "(stopped at " + String(maxEntries) + " entries)\n";
  return out;
}

String sd::find(const String &path0, const String &needle0, int maxHits) {
  NEED_CARD();
  Lock l; String needle = needle0; needle.toLowerCase(); String out; int n = 0;
  std::function<void(const String &, int)> walk = [&](const String &dir, int depth) {
    FsFile d; if (!d.open(&s_vol, dir.c_str(), O_RDONLY)) return;
    FsFile f;
    while (n < maxHits && f.openNext(&d, O_RDONLY)) {
      String name = nameOf(f), full = norm(dir + "/" + name); bool dirp = f.isDir(); uint64_t sz = f.fileSize(); f.close();
      name.toLowerCase();
      if (name.indexOf(needle) >= 0) { out += (dirp ? "[dir] " : "") + full + (dirp ? "" : " (" + human(sz) + ")") + "\n"; n++; }
      if (dirp && depth < 10) walk(full, depth + 1);
    }
    d.close();
  };
  walk(norm(path0), 0);
  return out.length() ? out : "Nothing named like '" + needle0 + "'.";
}

bool sd::readBytes(const String &path0, uint32_t off, uint32_t len, String *out, String *err) {
  if (!ready()) { *err = "no SD card"; return false; }
  Lock l; String p = norm(path0); FsFile f;
  if (!f.open(&s_vol, p.c_str(), O_RDONLY) || f.isDir()) { *err = "no such file " + p; return false; }
  uint64_t sz = f.fileSize(); if (off > sz) off = sz; len = (uint32_t)min<uint64_t>(len, sz - off);
  uint8_t *b = (uint8_t *)ps_malloc(len + 1); if (!b) { f.close(); *err = "out of memory"; return false; }
  f.seekSet(off); int got = f.read(b, len); f.close();
  out->clear(); if (got > 0) out->concat((const char *)b, got); free(b);    // concat with a length keeps NUL bytes
  return got >= 0;
}

String sd::read(const String &path0, uint32_t off, uint32_t maxBytes, bool b64) {
  NEED_CARD();
  Lock l; String p = norm(path0); FsFile f;
  if (!f.open(&s_vol, p.c_str(), O_RDONLY)) return "No such file: " + p;
  if (f.isDir()) { f.close(); return p + " is a folder; use sd_list."; }
  uint64_t sz = f.fileSize(); if (off > sz) off = sz;
  uint32_t len = (uint32_t)min<uint64_t>(maxBytes, sz - off);
  uint8_t *b = (uint8_t *)ps_malloc(len + 1); if (!b) { f.close(); return "Out of memory."; }
  f.seekSet(off); int got = f.read(b, len); f.close(); if (got < 0) got = 0;
  String head = "[" + p + ": bytes " + String(off) + "-" + String(off + got) + " of " + String((double)sz, 0) +
                (off + got < sz ? "; more: read again from offset " + String(off + got) : "") + "]\n";
  String body;
  if (b64) {
    size_t ol = 0; mbedtls_base64_encode(nullptr, 0, &ol, b, got);
    char *e = (char *)ps_malloc(ol + 1);
    if (e && mbedtls_base64_encode((unsigned char *)e, ol + 1, &ol, b, got) == 0) { e[ol] = 0; body = e; }
    free(e);
  } else {
    for (int i = 0; i < got; i++) if (b[i] == 0) { free(b); return head + "This looks like a binary file: read it with encoding base64."; }
    b[got] = 0; body = (const char *)b;
  }
  free(b);
  return head + body;
}

bool sd::writeBytes(const String &path0, const uint8_t *d, size_t n, bool append, String *err) {
  if (!ready()) { *err = "no SD card"; return false; }
  Lock l; String p = norm(path0);
  if (!mkdirs(parentOf(p))) { *err = "couldn't make folder " + parentOf(p); return false; }
  FsFile f;
  if (!f.open(&s_vol, p.c_str(), O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC))) { *err = "couldn't open " + p + " for writing"; return false; }
  size_t w = n ? f.write(d, n) : 0; f.close();
  if (w != n) { *err = "wrote only " + String(w) + " of " + String(n) + " bytes (card full?)"; return false; }
  return true;
}

String sd::write(const String &path0, const String &data, bool b64, bool append) {
  NEED_CARD();
  String err; String p = norm(path0);
  if (b64) {
    size_t ol = 0; mbedtls_base64_decode(nullptr, 0, &ol, (const unsigned char *)data.c_str(), data.length());
    uint8_t *b = (uint8_t *)ps_malloc(ol + 1); if (!b) return "Out of memory.";
    if (mbedtls_base64_decode(b, ol + 1, &ol, (const unsigned char *)data.c_str(), data.length())) { free(b); return "That isn't valid base64."; }
    bool ok = writeBytes(p, b, ol, append, &err); free(b);
    return ok ? (append ? "Appended " : "Wrote ") + String((unsigned)ol) + " bytes to " + p + "." : "Write failed: " + err;
  }
  return writeBytes(p, (const uint8_t *)data.c_str(), data.length(), append, &err)
           ? (append ? "Appended " : "Wrote ") + String(data.length()) + " bytes to " + p + "." : "Write failed: " + err;
}

String sd::mkdir(const String &path0) {
  NEED_CARD();
  Lock l; String p = norm(path0);
  return mkdirs(p) ? "Folder " + p + " is there." : "Couldn't make " + p + ".";
}

static bool rmTree(const String &p, int *count) {
  if (!isDir(p)) { bool ok = s_vol.remove(p.c_str()); if (ok) (*count)++; return ok; }
  std::vector<String> kids;
  { FsFile d; if (!d.open(&s_vol, p.c_str(), O_RDONLY)) return false;
    FsFile f; while (f.openNext(&d, O_RDONLY)) { kids.push_back(norm(p + "/" + nameOf(f))); f.close(); } d.close(); }
  for (auto &k : kids) if (!rmTree(k, count)) return false;
  bool ok = s_vol.rmdir(p.c_str()); if (ok) (*count)++;
  return ok;
}
String sd::remove(const String &path0, bool recursive) {
  NEED_CARD();
  Lock l; String p = norm(path0);
  if (p == "/") return "I won't delete the whole card in one go; delete its folders and files by name.";
  if (!s_vol.exists(p.c_str())) return "No such file or folder: " + p;
  if (!isDir(p)) return s_vol.remove(p.c_str()) ? "Deleted " + p + "." : "Couldn't delete " + p + ".";
  if (!recursive) return s_vol.rmdir(p.c_str()) ? "Removed folder " + p + "." : p + " isn't empty: set recursive to delete it with everything in it.";
  int n = 0; bool ok = rmTree(p, &n);
  return ok ? "Deleted " + p + " (" + String(n) + " items)." : "Stopped after deleting " + String(n) + " items in " + p + ".";
}

String sd::move(const String &a0, const String &b0) {
  NEED_CARD();
  Lock l; String a = norm(a0), b = norm(b0);
  if (!s_vol.exists(a.c_str())) return "No such file or folder: " + a;
  if (s_vol.exists(b.c_str())) return b + " already exists; delete it first or pick another name.";
  if (!mkdirs(parentOf(b))) return "Couldn't make folder " + parentOf(b) + ".";
  return s_vol.rename(a.c_str(), b.c_str()) ? "Moved " + a + " to " + b + "." : "Couldn't move " + a + ".";
}

static bool copyTree(const String &a, const String &b, uint8_t *buf, int *count) {
  if (isDir(a)) {
    if (!mkdirs(b)) return false;
    std::vector<String> kids;
    { FsFile d; if (!d.open(&s_vol, a.c_str(), O_RDONLY)) return false;
      FsFile f; while (f.openNext(&d, O_RDONLY)) { kids.push_back(nameOf(f)); f.close(); } d.close(); }
    for (auto &k : kids) if (!copyTree(norm(a + "/" + k), norm(b + "/" + k), buf, count)) return false;
    return true;
  }
  if (!mkdirs(parentOf(b))) return false;
  FsFile src, dst;
  if (!src.open(&s_vol, a.c_str(), O_RDONLY)) return false;
  if (!dst.open(&s_vol, b.c_str(), O_WRONLY | O_CREAT | O_TRUNC)) { src.close(); return false; }
  bool ok = true;
  for (;;) { int r = src.read(buf, 8192); if (r <= 0) { ok = r == 0; break; } if (dst.write(buf, r) != (size_t)r) { ok = false; break; } }
  src.close(); dst.close(); if (ok) (*count)++;
  return ok;
}
String sd::copy(const String &a0, const String &b0) {
  NEED_CARD();
  Lock l; String a = norm(a0), b = norm(b0);
  if (!s_vol.exists(a.c_str())) return "No such file or folder: " + a;
  if (s_vol.exists(b.c_str())) return b + " already exists; delete it first or pick another name.";
  if (b.startsWith(a + "/")) return "Can't copy a folder into itself.";
  uint8_t *buf = (uint8_t *)ps_malloc(8192); if (!buf) return "Out of memory.";
  int n = 0; bool ok = copyTree(a, b, buf, &n); free(buf);
  return ok ? "Copied " + a + " to " + b + " (" + String(n) + " files)." : "Copy failed after " + String(n) + " files (card full?).";
}

bool sd::listNames(const String &path0, std::function<void(const char *, bool, uint32_t)> each, String *err) {
  if (!ready()) { *err = "no SD card"; return false; }
  Lock l; FsFile d;
  if (!d.open(&s_vol, norm(path0).c_str(), O_RDONLY) || !d.isDir()) { *err = "no such folder"; return false; }
  FsFile f; while (f.openNext(&d, O_RDONLY)) { String n = nameOf(f); each(n.c_str(), f.isDir(), f.isDir() ? 0 : (uint32_t)f.fileSize()); f.close(); }
  d.close();
  return true;
}
bool sd::exists(const String &p) { if (!ready()) return false; Lock l; String q = norm(p); return q == "/" || s_vol.exists(q.c_str()); }
int64_t sd::size(const String &p) {
  if (!ready()) return -1; Lock l; FsFile f; if (!f.open(&s_vol, norm(p).c_str(), O_RDONLY)) return -1;
  int64_t s = f.isDir() ? 0 : (int64_t)f.fileSize(); f.close(); return s;
}
