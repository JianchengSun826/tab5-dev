#include "board_includes.h"
#include "schedule_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ScheduleItem g_items[kMaxItems];
static int g_count = 0;
static uint32_t g_next_id = 1;
static bool g_ready = false;
static bool g_index_loaded = false;
static bool g_fs_mounted = false;
static bool g_fs_format_attempted = false;
static Preferences g_prefs;

static bool recoverInterruptedSave();
static bool loadIndex();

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

static bool writeLe16(File& f, uint16_t v) {
  uint8_t b[2] = {static_cast<uint8_t>(v & 0xFF), static_cast<uint8_t>((v >> 8) & 0xFF)};
  return f.write(b, 2) == 2;
}

static bool writeLe32(File& f, uint32_t v) {
  uint8_t b[4] = {
      static_cast<uint8_t>(v & 0xFF),
      static_cast<uint8_t>((v >> 8) & 0xFF),
      static_cast<uint8_t>((v >> 16) & 0xFF),
      static_cast<uint8_t>((v >> 24) & 0xFF),
  };
  return f.write(b, 4) == 4;
}

static void wavTempPathFor(uint32_t id, char* out, size_t out_len) {
  snprintf(out, out_len, "/r%lu.tmp", static_cast<unsigned long>(id));
}

static void wavBackupPathFor(uint32_t id, char* out, size_t out_len) {
  snprintf(out, out_len, "/r%lu.bak", static_cast<unsigned long>(id));
}

static bool writeAll(File& f, const uint8_t* data, size_t len) {
  return f.write(data, len) == len;
}

static bool writeWavTemp(uint32_t id, const int16_t* samples, size_t sample_count) {
  char path[24];
  wavTempPathFor(id, path, sizeof(path));
  if (LittleFS.exists(path)) {
    LittleFS.remove(path);
  }
  File f = LittleFS.open(path, "w");
  if (!f) {
    return false;
  }
  const uint32_t data_bytes = static_cast<uint32_t>(sample_count * sizeof(int16_t));
  bool ok = writeAll(f, reinterpret_cast<const uint8_t*>("RIFF"), 4);
  ok = ok && writeLe32(f, 36 + data_bytes);
  ok = ok && writeAll(f, reinterpret_cast<const uint8_t*>("WAVE"), 4);
  ok = ok && writeAll(f, reinterpret_cast<const uint8_t*>("fmt "), 4);
  ok = ok && writeLe32(f, 16);
  ok = ok && writeLe16(f, 1);
  ok = ok && writeLe16(f, 1);
  ok = ok && writeLe32(f, kSampleRate);
  ok = ok && writeLe32(f, kSampleRate * 2);
  ok = ok && writeLe16(f, 2);
  ok = ok && writeLe16(f, 16);
  ok = ok && writeAll(f, reinterpret_cast<const uint8_t*>("data"), 4);
  ok = ok && writeLe32(f, data_bytes);
  size_t written = ok ? f.write(reinterpret_cast<const uint8_t*>(samples), data_bytes) : 0;
  f.flush();
  f.close();
  if (!ok || written != data_bytes) {
    LittleFS.remove(path);
    return false;
  }
  return true;
}

static bool commitWavTemp(uint32_t id) {
  char path[24];
  char tmp[24];
  char bak[24];
  wavPathFor(id, path, sizeof(path));
  wavTempPathFor(id, tmp, sizeof(tmp));
  wavBackupPathFor(id, bak, sizeof(bak));
  if (LittleFS.exists(bak)) {
    LittleFS.remove(bak);
  }
  bool had_old = LittleFS.exists(path);
  if (had_old && !LittleFS.rename(path, bak)) {
    LittleFS.remove(tmp);
    return false;
  }
  if (!LittleFS.rename(tmp, path)) {
    if (had_old) {
      LittleFS.rename(bak, path);
    }
    LittleFS.remove(tmp);
    return false;
  }
  return true;
}

static void discardWavTemp(uint32_t id) {
  char tmp[24];
  wavTempPathFor(id, tmp, sizeof(tmp));
  if (LittleFS.exists(tmp)) {
    LittleFS.remove(tmp);
  }
}

static void finishWavCommit(uint32_t id, bool keep_new) {
  char path[24];
  char bak[24];
  wavPathFor(id, path, sizeof(path));
  wavBackupPathFor(id, bak, sizeof(bak));
  if (!LittleFS.exists(bak)) {
    if (!keep_new && LittleFS.exists(path)) {
      LittleFS.remove(path);
    }
    return;
  }
  if (keep_new) {
    LittleFS.remove(bak);
    return;
  }
  if (LittleFS.exists(path)) {
    LittleFS.remove(path);
  }
  LittleFS.rename(bak, path);
}

static const char* kSaveJournal = "/save.jnl";

static bool restoreMissingFile(const char* final_path, const char* backup_path) {
  if (LittleFS.exists(final_path) || !LittleFS.exists(backup_path)) {
    return true;
  }
  return LittleFS.rename(backup_path, final_path) && LittleFS.exists(final_path);
}

static bool replaceFileAtomically(const char* final_path, const char* temp_path, const char* backup_path, bool keep_backup) {
  // If the live index is missing, the backup may be the only remaining copy.
  // 正式索引不在时，备份可能是仅剩的一份，不能先删掉。
  if (LittleFS.exists(backup_path) && LittleFS.exists(final_path)) {
    LittleFS.remove(backup_path);
  }
  bool had_old = LittleFS.exists(final_path);
  if (had_old && !LittleFS.rename(final_path, backup_path)) {
    LittleFS.remove(temp_path);
    return false;
  }
  if (!LittleFS.rename(temp_path, final_path)) {
    if (had_old) {
      // Put the previous index back in this same save if the new file did not land.
      // 新索引没装上时，这一次保存里就把备份改回正式索引。
      LittleFS.rename(backup_path, final_path);
    }
    LittleFS.remove(temp_path);
    return false;
  }
  if (!keep_backup && LittleFS.exists(final_path) && LittleFS.exists(backup_path)) {
    LittleFS.remove(backup_path);
  }
  return true;
}

static bool saveIndexInternal(bool keep_backup) {
  const char* temp_path = "/schedule.tmp";
  const char* backup_path = "/schedule.bak";
  // A previous replace may have left only the backup. Restore it before writing again.
  // 上次替换若只剩备份，先恢复正式索引，再继续保存。
  if (!restoreMissingFile(kIndexPath, backup_path)) {
    g_ready = false;
    return false;
  }
  File f = LittleFS.open(temp_path, "w");
  if (!f) {
    return false;
  }
  bool ok = f.println("V1") > 0;
  for (int i = 0; ok && i < g_count; ++i) {
    ScheduleItem item = g_items[i];
    sanitizeTitle(item.title);
    int n = f.printf("%lu\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%u\t%u\t%s\n",
                     static_cast<unsigned long>(item.id),
                     item.year, item.month, item.day, item.hour, item.minute,
                     item.lead_min, item.lang, item.dismissed, item.has_wav, item.title);
    ok = n > 0;
  }
  f.flush();
  f.close();
  if (!ok) {
    LittleFS.remove(temp_path);
    return false;
  }
  if (!replaceFileAtomically(kIndexPath, temp_path, backup_path, keep_backup)) {
    if (!restoreMissingFile(kIndexPath, backup_path)) {
      g_ready = false;
    }
    return false;
  }
  g_prefs.putUInt("next_id", g_next_id);
  // A successful write means the live index is back, so storage can be used again.
  // 索引写成功，说明存储已经恢复，可以继续保存。
  g_index_loaded = true;
  g_ready = true;
  return true;
}

static bool mountFilesystem() {
  if (g_fs_mounted) {
    return true;
  }
  // Format only on the first mount attempt. A later retry must not wipe the flash.
  // 只在第一次挂载时允许格式化。之后重试不能清掉闪存。
  bool format_on_fail = !g_fs_format_attempted;
  g_fs_format_attempted = true;
  if (!LittleFS.begin(format_on_fail)) {
    return false;
  }
  g_fs_mounted = true;
  return true;
}

// Reload only when the in-memory schedule was never loaded. A reload would drop
// a dismiss or delete that has not been written yet.
// 只有内存里还没有日程时才重载，避免丢掉尚未写入的关闭或删除。
static bool recoverStore() {
  if (g_ready) {
    return true;
  }
  if (!mountFilesystem()) {
    g_ready = false;
    return false;
  }
  if (!g_index_loaded) {
    if (!recoverInterruptedSave() || !loadIndex()) {
      g_ready = false;
      g_index_loaded = false;
      return false;
    }
    g_index_loaded = true;
    g_ready = true;
    storeSort();
    return true;
  }
  // Memory still holds the schedule. Put the live index back if only the backup remains.
  // 内存里还有日程。如果只剩备份，先把正式索引恢复回来。
  if (!restoreMissingFile(kIndexPath, "/schedule.bak")) {
    g_ready = false;
    return false;
  }
  g_ready = true;
  return true;
}

bool storeSaveIndex() {
  if (!g_index_loaded && !recoverStore()) {
    return false;
  }
  return saveIndexInternal(false);
}

static bool writeSaveJournal(uint32_t id) {
  File f = LittleFS.open(kSaveJournal, "w");
  if (!f) {
    return false;
  }
  int n = f.printf("%lu\n", static_cast<unsigned long>(id));
  f.flush();
  f.close();
  if (n <= 0) {
    LittleFS.remove(kSaveJournal);
    return false;
  }
  return true;
}

static void removeIfExists(const char* path) {
  if (LittleFS.exists(path)) {
    LittleFS.remove(path);
  }
}

static const char* baseName(const char* name) {
  if (!name) {
    return "";
  }
  const char* slash = strrchr(name, '/');
  return slash ? slash + 1 : name;
}

static bool endsWith(const char* name, const char* suffix) {
  size_t n = strlen(name);
  size_t s = strlen(suffix);
  return n >= s && strcmp(name + n - s, suffix) == 0;
}

static void removeLeftoverBackups() {
  File root = LittleFS.open("/");
  if (!root) {
    return;
  }
  File entry = root.openNextFile();
  while (entry) {
    const char* name = baseName(entry.name());
    bool drop = endsWith(name, ".bak") || endsWith(name, ".tmp");
    char path[32];
    snprintf(path, sizeof(path), "/%s", name);
    entry.close();
    if (drop) {
      LittleFS.remove(path);
    }
    entry = root.openNextFile();
  }
  root.close();
}

static bool indexFileHasId(uint32_t id) {
  if (!LittleFS.exists(kIndexPath)) {
    return false;
  }
  File f = LittleFS.open(kIndexPath, "r");
  if (!f) {
    return false;
  }
  f.readStringUntil('\n');
  bool found = false;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) {
      continue;
    }
    uint32_t line_id = strtoul(line.c_str(), nullptr, 10);
    if (line_id == id) {
      found = true;
      break;
    }
  }
  f.close();
  return found;
}

static void removeLeftoverTemps() {
  File root = LittleFS.open("/");
  if (!root) {
    return;
  }
  File entry = root.openNextFile();
  while (entry) {
    const char* name = baseName(entry.name());
    bool drop = endsWith(name, ".tmp");
    char path[32];
    snprintf(path, sizeof(path), "/%s", name);
    entry.close();
    if (drop) {
      LittleFS.remove(path);
    }
    entry = root.openNextFile();
  }
  root.close();
}

static bool recoverInterruptedSave() {
  if (!LittleFS.exists(kSaveJournal)) {
    // Keep .bak files until loadIndex can restore them if the live file is missing.
    // 先留下 .bak。如果正式文件不在，loadIndex 还要用备份恢复。
    removeLeftoverTemps();
    return true;
  }
  uint32_t id = 0;
  File journal = LittleFS.open(kSaveJournal, "r");
  if (journal) {
    String line = journal.readStringUntil('\n');
    journal.close();
    id = strtoul(line.c_str(), nullptr, 10);
  }
  // A leftover index backup means the new index was written but the save
  // was not finished, so roll the index back before deciding the WAV.
  // 索引备份还在，说明新索引写过但保存没结束，先退回旧索引再处理录音。
  if (LittleFS.exists("/schedule.bak")) {
    removeIfExists(kIndexPath);
    if (!LittleFS.rename("/schedule.bak", kIndexPath) || !LittleFS.exists(kIndexPath)) {
      return false;
    }
  }
  removeIfExists("/schedule.tmp");
  if (id != 0) {
    char path[24];
    char bak[24];
    char tmp[24];
    wavPathFor(id, path, sizeof(path));
    wavBackupPathFor(id, bak, sizeof(bak));
    wavTempPathFor(id, tmp, sizeof(tmp));
    removeIfExists(tmp);
    if (LittleFS.exists(bak)) {
      removeIfExists(path);
      LittleFS.rename(bak, path);
    } else if (!indexFileHasId(id)) {
      // The new recording never made it into the saved index.
      // 这份新录音还没写进已保存的索引，不能留下来。
      removeIfExists(path);
    }
  }
  if (!LittleFS.exists(kIndexPath) && LittleFS.exists("/schedule.bak")) {
    return false;
  }
  removeIfExists(kSaveJournal);
  removeLeftoverBackups();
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
    char bak[24];
    wavBackupPathFor(item.id, bak, sizeof(bak));
    if (LittleFS.exists(bak)) {
      LittleFS.rename(bak, path);
    }
  }
  if (item.has_wav && !LittleFS.exists(path)) {
    item.has_wav = 0;
  }
  g_items[g_count++] = item;
}

static bool loadIndex() {
  g_count = 0;
  const char* backup_path = "/schedule.bak";
  if (!restoreMissingFile(kIndexPath, backup_path)) {
    return false;
  }
  if (LittleFS.exists(kIndexPath) && LittleFS.exists(backup_path)) {
    LittleFS.remove(backup_path);
  }
  if (!LittleFS.exists(kIndexPath)) {
    // No index and no backup is a first boot. A leftover backup must not be treated as empty.
    // 没有索引也没有备份，才是第一次启动。备份还在时不能当成空日程。
    return !LittleFS.exists(backup_path);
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
  removeLeftoverBackups();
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
  if (!mountFilesystem()) {
    g_ready = false;
    g_index_loaded = false;
    return false;
  }
  if (!recoverInterruptedSave()) {
    g_ready = false;
    g_index_loaded = false;
    return false;
  }
  g_index_loaded = loadIndex();
  g_ready = g_index_loaded;
  if (g_ready) {
    storeSort();
  }
  return g_ready;
}

bool storeReady() {
  if (!g_ready) {
    recoverStore();
  }
  return g_ready;
}

size_t storeFreeBytes() {
  if (!storeReady()) {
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

uint32_t storeNextId() {
  // Load the index first so a draft created while storage was down does not reuse an id.
  // 先加载索引，避免存储恢复前建的草稿占用已有编号。
  recoverStore();
  return g_next_id;
}

bool storeUpsert(const ScheduleItem& item, const int16_t* samples, size_t sample_count, bool create_new) {
  if (!recoverStore()) {
    return false;
  }
  ScheduleItem copy = item;
  if (create_new) {
    // The draft may have taken its id before recovery loaded the saved items.
    // 草稿可能在恢复加载之前就取了编号，新建时不能拿它去覆盖已有条目。
    copy.id = g_next_id == 0 ? 1 : g_next_id;
    while (storeFindById(copy.id) >= 0) {
      if (copy.id == UINT32_MAX) {
        return false;
      }
      ++copy.id;
    }
  }
  int idx = storeFindById(copy.id);
  bool inserting = idx < 0;
  if (create_new && !inserting) {
    return false;
  }
  if (inserting && g_count >= kMaxItems) {
    return false;
  }
  sanitizeTitle(copy.title);
  bool wrote_wav = false;
  if (samples && sample_count > 0) {
    size_t need = sample_count * sizeof(int16_t) + 256;
    if (storeFreeBytes() < need) {
      return false;
    }
    if (!writeWavTemp(copy.id, samples, sample_count)) {
      discardWavTemp(copy.id);
      return false;
    }
    if (!writeSaveJournal(copy.id)) {
      discardWavTemp(copy.id);
      return false;
    }
    if (!commitWavTemp(copy.id)) {
      discardWavTemp(copy.id);
      removeIfExists(kSaveJournal);
      return false;
    }
    copy.has_wav = 1;
    wrote_wav = true;
  }
  ScheduleItem previous;
  bool had_previous = !inserting;
  if (had_previous) {
    previous = g_items[idx];
  } else {
    idx = g_count;
    g_items[g_count++] = copy;
  }
  if (!inserting) {
    g_items[idx] = copy;
  }
  uint32_t previous_next = g_next_id;
  if (copy.id >= g_next_id) {
    g_next_id = copy.id + 1;
  }
  storeSort();
  if (!saveIndexInternal(wrote_wav)) {
    if (inserting) {
      int now = storeFindById(copy.id);
      if (now >= 0) {
        for (int i = now; i < g_count - 1; ++i) {
          g_items[i] = g_items[i + 1];
        }
        --g_count;
      }
    } else {
      int now = storeFindById(previous.id);
      if (now >= 0) {
        g_items[now] = previous;
      }
      storeSort();
    }
    g_next_id = previous_next;
    if (wrote_wav) {
      finishWavCommit(copy.id, false);
      removeIfExists(kSaveJournal);
    }
    return false;
  }
  if (wrote_wav) {
    // Keep both backups until the journal is gone. Boot rolls back while the journal remains.
    // 日志删掉之前保留两份备份。日志还在时，开机按未完成保存回退。
    removeIfExists(kSaveJournal);
    finishWavCommit(copy.id, true);
    removeIfExists("/schedule.bak");
  }
  return true;
}

bool storeDelete(uint32_t id) {
  if (!recoverStore()) {
    return false;
  }
  int idx = storeFindById(id);
  if (idx < 0) {
    return false;
  }
  ScheduleItem removed = g_items[idx];
  for (int i = idx; i < g_count - 1; ++i) {
    g_items[i] = g_items[i + 1];
  }
  --g_count;
  if (!storeSaveIndex()) {
    if (g_count < kMaxItems) {
      g_items[g_count++] = removed;
      storeSort();
    }
    return false;
  }
  char path[24];
  wavPathFor(id, path, sizeof(path));
  if (LittleFS.exists(path)) {
    LittleFS.remove(path);
  }
  char bak[24];
  wavBackupPathFor(id, bak, sizeof(bak));
  if (LittleFS.exists(bak)) {
    LittleFS.remove(bak);
  }
  return true;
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
