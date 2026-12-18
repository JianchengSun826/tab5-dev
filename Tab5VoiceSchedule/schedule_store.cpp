#include "board_includes.h"
#include "schedule_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ScheduleItem g_items[kMaxItems];
static int g_count = 0;
static uint32_t g_next_id = 1;
static bool g_ready = false;
static Preferences g_prefs;

static bool leapYear(int year) {
  return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int daysInMonth(int year, int month) {
  static const int kDays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) {
    return 30;
  }
  if (month == 2 && leapYear(year)) {
    return 29;
  }
  return kDays[month];
}

int64_t civilMinutes(int year, int month, int day, int hour, int minute) {
  int64_t days = 0;
  for (int y = 2000; y < year; ++y) {
    days += leapYear(y) ? 366 : 365;
  }
  for (int m = 1; m < month; ++m) {
    days += daysInMonth(year, m);
  }
  days += (day - 1);
  return days * 24 * 60 + hour * 60 + minute;
}

bool titleHasCjk(const char* title) {
  if (!title) {
    return false;
  }
  const unsigned char* p = reinterpret_cast<const unsigned char*>(title);
  while (*p) {
    if (*p >= 0xE0) {
      return true;
    }
    ++p;
  }
  return false;
}

void copyTitle(char* dst, size_t dst_len, const char* src) {
  if (!dst || dst_len == 0) {
    return;
  }
  dst[0] = 0;
  if (!src) {
    return;
  }
  strncpy(dst, src, dst_len - 1);
  dst[dst_len - 1] = 0;
}

void wavPathFor(uint32_t id, char* out, size_t out_len) {
  snprintf(out, out_len, "/r%lu.wav", static_cast<unsigned long>(id));
}

static void sanitizeTitle(char* title) {
  for (char* p = title; *p; ++p) {
    if (*p == '\t' || *p == '\n' || *p == '\r') {
      *p = ' ';
    }
  }
}

static void writeLe16(File& f, uint16_t v) {
  uint8_t b[2] = {static_cast<uint8_t>(v & 0xFF), static_cast<uint8_t>((v >> 8) & 0xFF)};
  f.write(b, 2);
}

static void writeLe32(File& f, uint32_t v) {
  uint8_t b[4] = {
      static_cast<uint8_t>(v & 0xFF),
      static_cast<uint8_t>((v >> 8) & 0xFF),
      static_cast<uint8_t>((v >> 16) & 0xFF),
      static_cast<uint8_t>((v >> 24) & 0xFF),
  };
  f.write(b, 4);
}

static bool writeWavFile(uint32_t id, const int16_t* samples, size_t sample_count) {
  char path[24];
  wavPathFor(id, path, sizeof(path));
  File f = LittleFS.open(path, "w");
  if (!f) {
    return false;
  }
  const uint32_t data_bytes = static_cast<uint32_t>(sample_count * sizeof(int16_t));
  f.write(reinterpret_cast<const uint8_t*>("RIFF"), 4);
  writeLe32(f, 36 + data_bytes);
  f.write(reinterpret_cast<const uint8_t*>("WAVE"), 4);
  f.write(reinterpret_cast<const uint8_t*>("fmt "), 4);
  writeLe32(f, 16);
  writeLe16(f, 1);
  writeLe16(f, 1);
  writeLe32(f, kSampleRate);
  writeLe32(f, kSampleRate * 2);
  writeLe16(f, 2);
  writeLe16(f, 16);
  f.write(reinterpret_cast<const uint8_t*>("data"), 4);
  writeLe32(f, data_bytes);
  size_t written = f.write(reinterpret_cast<const uint8_t*>(samples), data_bytes);
  f.close();
  return written == data_bytes;
}

bool storeSaveIndex() {
  File f = LittleFS.open(kIndexPath, "w");
  if (!f) {
    return false;
  }
  f.println("V1");
  for (int i = 0; i < g_count; ++i) {
    ScheduleItem item = g_items[i];
    sanitizeTitle(item.title);
    f.printf("%lu\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%u\t%u\t%s\n",
             static_cast<unsigned long>(item.id),
             item.year, item.month, item.day, item.hour, item.minute,
             item.lead_min, item.lang, item.dismissed, item.has_wav, item.title);
  }
  f.close();
  g_prefs.putUInt("next_id", g_next_id);
  return true;
}

static void parseLine(char* line) {
  if (g_count >= kMaxItems) {
    return;
  }
  ScheduleItem item;
  char* save = nullptr;
  char* tok = strtok_r(line, "\t", &save);
  if (!tok) return;
  item.id = strtoul(tok, nullptr, 10);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.year = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.month = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.day = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.hour = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.minute = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.lead_min = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.lang = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.dismissed = atoi(tok);
  tok = strtok_r(nullptr, "\t", &save); if (!tok) return; item.has_wav = atoi(tok);
  tok = strtok_r(nullptr, "\n", &save);
  copyTitle(item.title, sizeof(item.title), tok ? tok : "");
  if (item.id >= g_next_id) {
    g_next_id = item.id + 1;
  }
  char path[24];
  wavPathFor(item.id, path, sizeof(path));
  if (item.has_wav && !LittleFS.exists(path)) {
    item.has_wav = 0;
  }
  g_items[g_count++] = item;
}

static bool loadIndex() {
  g_count = 0;
  if (!LittleFS.exists(kIndexPath)) {
    return true;
  }
  File f = LittleFS.open(kIndexPath, "r");
  if (!f) {
    return false;
  }
  String header = f.readStringUntil('\n');
  header.trim();
  while (f.available() && g_count < kMaxItems) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) {
      continue;
    }
    char buf[192];
    strncpy(buf, line.c_str(), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    parseLine(buf);
  }
  f.close();
  return true;
}

void storeSort() {
  for (int i = 0; i < g_count; ++i) {
    for (int j = i + 1; j < g_count; ++j) {
      int64_t a = civilMinutes(g_items[i].year, g_items[i].month, g_items[i].day, g_items[i].hour, g_items[i].minute);
      int64_t b = civilMinutes(g_items[j].year, g_items[j].month, g_items[j].day, g_items[j].hour, g_items[j].minute);
      if (b < a || (b == a && g_items[j].id < g_items[i].id)) {
        ScheduleItem tmp = g_items[i];
        g_items[i] = g_items[j];
        g_items[j] = tmp;
      }
    }
  }
}

bool storeBegin() {
  g_prefs.begin(kPrefsNs, false);
  g_next_id = g_prefs.getUInt("next_id", 1);
  if (g_next_id == 0) {
    g_next_id = 1;
  }
  if (!LittleFS.begin(true)) {
    g_ready = false;
    return false;
  }
  g_ready = loadIndex();
  storeSort();
  return g_ready;
}

bool storeReady() { return g_ready; }

size_t storeFreeBytes() {
  if (!g_ready) {
    return 0;
  }
  size_t total = LittleFS.totalBytes();
  size_t used = LittleFS.usedBytes();
  return total > used ? total - used : 0;
}

int storeCount() { return g_count; }

const ScheduleItem* storeItem(int index) {
  if (index < 0 || index >= g_count) {
    return nullptr;
  }
  return &g_items[index];
}

ScheduleItem* storeMutable(int index) {
  if (index < 0 || index >= g_count) {
    return nullptr;
  }
  return &g_items[index];
}

int storeFindById(uint32_t id) {
  for (int i = 0; i < g_count; ++i) {
    if (g_items[i].id == id) {
      return i;
    }
  }
  return -1;
}

uint32_t storeNextId() { return g_next_id; }

bool storeUpsert(const ScheduleItem& item, const int16_t* samples, size_t sample_count) {
  if (!g_ready) {
    return false;
  }
  int idx = storeFindById(item.id);
  if (idx < 0) {
    if (g_count >= kMaxItems) {
      return false;
    }
    idx = g_count++;
  }
  ScheduleItem copy = item;
  sanitizeTitle(copy.title);
  if (samples && sample_count > 0) {
    size_t need = sample_count * sizeof(int16_t) + 128;
    if (storeFreeBytes() < need && !copy.has_wav) {
      return false;
    }
    if (!writeWavFile(copy.id, samples, sample_count)) {
      return false;
    }
    copy.has_wav = 1;
  }
  g_items[idx] = copy;
  if (copy.id >= g_next_id) {
    g_next_id = copy.id + 1;
  }
  storeSort();
  return storeSaveIndex();
}

bool storeDelete(uint32_t id) {
  int idx = storeFindById(id);
  if (idx < 0) {
    return false;
  }
  char path[24];
  wavPathFor(id, path, sizeof(path));
  if (LittleFS.exists(path)) {
    LittleFS.remove(path);
  }
  for (int i = idx; i < g_count - 1; ++i) {
    g_items[i] = g_items[i + 1];
  }
  --g_count;
  return storeSaveIndex();
}

bool storeLoadWav(uint32_t id, int16_t** samples_out, size_t* count_out) {
  if (!samples_out || !count_out) {
    return false;
  }
  *samples_out = nullptr;
  *count_out = 0;
  char path[24];
  wavPathFor(id, path, sizeof(path));
  File f = LittleFS.open(path, "r");
  if (!f) {
    return false;
  }
  size_t size = f.size();
  if (size <= 44) {
    f.close();
    return false;
  }
  uint8_t header[44];
  if (f.read(header, 44) != 44) {
    f.close();
    return false;
  }
  size_t data_bytes = size - 44;
  size_t count = data_bytes / 2;
  int16_t* buf = static_cast<int16_t*>(heap_caps_malloc(count * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!buf) {
    buf = static_cast<int16_t*>(malloc(count * sizeof(int16_t)));
  }
  if (!buf) {
    f.close();
    return false;
  }
  size_t got = f.read(reinterpret_cast<uint8_t*>(buf), count * sizeof(int16_t));
  f.close();
  if (got != count * sizeof(int16_t)) {
    free(buf);
    return false;
  }
  *samples_out = buf;
  *count_out = count;
  return true;
}

int storeUpcomingIndices(int* out, int max_out, int today_year, int today_month, int today_day) {
  int n = 0;
  int64_t today0 = civilMinutes(today_year, today_month, today_day, 0, 0);
  for (int i = 0; i < g_count && n < max_out; ++i) {
    int64_t when = civilMinutes(g_items[i].year, g_items[i].month, g_items[i].day, g_items[i].hour, g_items[i].minute);
    bool upcoming = when >= today0;
    bool overdue_open = when < today0 && !g_items[i].dismissed;
    if (upcoming || overdue_open) {
      out[n++] = i;
    }
  }
  return n;
}
