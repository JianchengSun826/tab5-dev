#include "board_includes.h"
#include "app_ui.h"
#include "audio_io.h"
#include "config.h"
#include "pinyin_dict.h"
#include "schedule_store.h"
#include "wifi_clock.h"

#include <stdio.h>
#include <string.h>

enum Screen {
  ScreenHome,
  ScreenRecord,
  ScreenConfirm,
  ScreenDetail,
  ScreenClock,
  ScreenWifi,
  ScreenKeyboard,
  ScreenReminder,
};

enum KbTarget {
  KbTitle,
  KbSsid,
  KbPass,
};

struct Btn {
  int x, y, w, h;
};

static Screen g_screen = ScreenHome;
static Screen g_return_screen = ScreenHome;
static bool g_dirty = true;
static ClockSettings g_settings;
static ScheduleItem g_draft;
static bool g_draft_has_new_audio = false;
static bool g_editing_existing = false;
static uint32_t g_detail_id = 0;
static uint32_t g_reminder_id = 0;
static uint32_t g_last_tone_ms = 0;
static uint32_t g_last_clock_draw_ms = 0;
static int g_home_page = 0;
static int g_now_y = 2026, g_now_mo = 1, g_now_d = 1, g_now_h = 0, g_now_mi = 0, g_now_s = 0;

static KbTarget g_kb_target = KbTitle;
static bool g_kb_zh = true;
static char g_kb_buf[kTitleMaxBytes + 1];
static char g_pinyin[12];
static char g_candidates[32][5];
static int g_candidate_count = 0;
static int g_candidate_page = 0;
static bool g_kb_shift = false;
static bool g_kb_symbols = false;
static constexpr int kCandidateSlots = 7;

static char g_status[80] = {0};
static uint32_t g_status_until = 0;

static const char* kZhPhrases[] = {"看牙医", "开会", "打电话", "吃药", "接孩子", "买菜"};
static const char* kEnPhrases[] = {"Dentist", "Meeting", "Call", "Medicine", "Pickup", "Groceries"};

static int W() { return M5.Display.width(); }
static int H() { return M5.Display.height(); }

static bool hit(const Btn& b, int x, int y) {
  return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h;
}

static void setStatus(const char* text) {
  strncpy(g_status, text, sizeof(g_status) - 1);
  g_status[sizeof(g_status) - 1] = 0;
  g_status_until = millis() + 2500;
  g_dirty = true;
}

static void refreshNow() {
  if (!rtcRead(g_now_y, g_now_mo, g_now_d, g_now_h, g_now_mi, g_now_s)) {
    g_now_y = 2000;
  }
}

static bool clockReady() {
  return g_settings.clock_ok && clockLooksValid();
}

static void useFont(bool large) {
  M5.Display.setFont(large ? &fonts::efontCN_24 : &fonts::efontCN_16);
}

static void drawBtn(const Btn& b, const char* label, uint16_t fill, uint16_t fg = TFT_WHITE) {
  M5.Display.fillRoundRect(b.x, b.y, b.w, b.h, 10, fill);
  M5.Display.drawRoundRect(b.x, b.y, b.w, b.h, 10, TFT_WHITE);
  useFont(true);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextColor(fg, fill);
  M5.Display.drawString(label, b.x + b.w / 2, b.y + b.h / 2);
}

static void drawHeader(const char* title) {
  M5.Display.fillRect(0, 0, W(), 64, 0x18C3);
  useFont(true);
  M5.Display.setTextDatum(middle_left);
  M5.Display.setTextColor(TFT_WHITE, 0x18C3);
  M5.Display.drawString(title, 16, 32);
  char clock[32];
  snprintf(clock, sizeof(clock), "%04d-%02d-%02d  %02d:%02d", g_now_y, g_now_mo, g_now_d, g_now_h, g_now_mi);
  M5.Display.setTextDatum(middle_right);
  M5.Display.drawString(clock, W() - 16, 32);
}

static void drawStatusBar() {
  if (g_status[0] && millis() < g_status_until) {
    useFont(false);
    M5.Display.setTextDatum(bottom_center);
    M5.Display.setTextColor(TFT_YELLOW, TFT_BLACK);
    M5.Display.drawString(g_status, W() / 2, H() - 6);
  }
}

static int64_t itemMinutes(const ScheduleItem& item) {
  return civilMinutes(item.year, item.month, item.day, item.hour, item.minute);
}

static int64_t nowMinutes() {
  return civilMinutes(g_now_y, g_now_mo, g_now_d, g_now_h, g_now_mi);
}

static bool reminderDue(const ScheduleItem& item) {
  if (item.dismissed) {
    return false;
  }
  int64_t now = nowMinutes();
  int64_t event = itemMinutes(item);
  int64_t remind = event - item.lead_min;
  return now >= remind && now <= event + 12 * 60;
}

static void clampDraftDate() {
  if (g_draft.month < 1) g_draft.month = 1;
  if (g_draft.month > 12) g_draft.month = 12;
  int dim = daysInMonth(g_draft.year, g_draft.month);
  if (g_draft.day < 1) g_draft.day = 1;
  if (g_draft.day > dim) g_draft.day = dim;
  if (g_draft.hour < 0) g_draft.hour = 0;
  if (g_draft.hour > 23) g_draft.hour = 23;
  if (g_draft.minute < 0) g_draft.minute = 0;
  if (g_draft.minute > 59) g_draft.minute = 59;
  if (g_draft.year < 2024) g_draft.year = 2024;
  if (g_draft.year > 2099) g_draft.year = 2099;
}

static void defaultDraftFromNow() {
  memset(&g_draft, 0, sizeof(g_draft));
  g_draft.id = storeNextId();
  g_draft.year = g_now_y;
  g_draft.month = g_now_mo;
  g_draft.day = g_now_d;
  g_draft.hour = g_now_h;
  g_draft.minute = g_now_mi + 10;
  if (g_draft.minute >= 60) {
    g_draft.minute -= 60;
    g_draft.hour += 1;
  }
  if (g_draft.hour >= 24) {
    g_draft.hour = 23;
    g_draft.minute = 59;
  }
  g_draft.lead_min = kDefaultLeadMin;
  g_draft.lang = LangZh;
  copyTitle(g_draft.title, sizeof(g_draft.title), "新日程");
  clampDraftDate();
}

static void utf8Backspace(char* s) {
  size_t n = strlen(s);
  if (n == 0) return;
  size_t i = n - 1;
  while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
    --i;
  }
  s[i] = 0;
}

static void utf8Append(char* s, size_t cap, const char* add) {
  size_t n = strlen(s);
  size_t a = strlen(add);
  if (n + a >= cap) {
    return;
  }
  memcpy(s + n, add, a + 1);
}

static const char* lookupExact(const char* py) {
  for (size_t i = 0; i < kPinyinDictCount; ++i) {
    if (strcmp(kPinyinDict[i].syllable, py) == 0) {
      return kPinyinDict[i].chars;
    }
  }
  return nullptr;
}

static void rebuildCandidates() {
  g_candidate_count = 0;
  g_candidate_page = 0;
  if (g_pinyin[0] == 0) {
    return;
  }
  const char* exact = lookupExact(g_pinyin);
  auto pushChar = [&](const char* utf8) {
    if (g_candidate_count >= 32) return;
    for (int i = 0; i < g_candidate_count; ++i) {
      if (strcmp(g_candidates[i], utf8) == 0) return;
    }
    strncpy(g_candidates[g_candidate_count], utf8, 4);
    g_candidates[g_candidate_count][4] = 0;
    ++g_candidate_count;
  };
  auto pushChars = [&](const char* chars) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(chars);
    while (*p && g_candidate_count < 32) {
      char one[5] = {0};
      int len = 1;
      if ((*p & 0x80) == 0) len = 1;
      else if ((*p & 0xE0) == 0xC0) len = 2;
      else if ((*p & 0xF0) == 0xE0) len = 3;
      else len = 4;
      memcpy(one, p, len);
      pushChar(one);
      p += len;
    }
  };
  if (exact) {
    pushChars(exact);
    return;
  }
  size_t n = strlen(g_pinyin);
  for (size_t i = 0; i < kPinyinDictCount && g_candidate_count < 32; ++i) {
    if (strncmp(kPinyinDict[i].syllable, g_pinyin, n) == 0) {
      const unsigned char* p = reinterpret_cast<const unsigned char*>(kPinyinDict[i].chars);
      if (*p) {
        char one[5] = {0};
        int len = ((*p & 0xF0) == 0xE0) ? 3 : 1;
        memcpy(one, p, len);
        pushChar(one);
      }
    }
  }
}

static void openKeyboard(KbTarget target, Screen ret) {
  g_kb_target = target;
  g_return_screen = ret;
  g_pinyin[0] = 0;
  g_candidate_count = 0;
  g_candidate_page = 0;
  g_kb_shift = false;
  g_kb_symbols = false;
  if (target == KbTitle) {
    copyTitle(g_kb_buf, sizeof(g_kb_buf), g_draft.title);
    g_kb_zh = g_draft.lang == LangZh;
  } else if (target == KbSsid) {
    strncpy(g_kb_buf, g_settings.ssid, sizeof(g_kb_buf) - 1);
    g_kb_buf[sizeof(g_kb_buf) - 1] = 0;
    g_kb_zh = false;
  } else {
    strncpy(g_kb_buf, g_settings.pass, sizeof(g_kb_buf) - 1);
    g_kb_buf[sizeof(g_kb_buf) - 1] = 0;
    g_kb_zh = false;
  }
  g_screen = ScreenKeyboard;
  g_dirty = true;
}

static void commitKeyboard() {
  if (g_kb_target == KbTitle) {
    copyTitle(g_draft.title, sizeof(g_draft.title), g_kb_buf[0] ? g_kb_buf : "未命名");
    g_draft.lang = titleHasCjk(g_draft.title) ? LangZh : LangEn;
  } else if (g_kb_target == KbSsid) {
    strncpy(g_settings.ssid, g_kb_buf, kSsidMax);
    g_settings.ssid[kSsidMax] = 0;
  } else {
    strncpy(g_settings.pass, g_kb_buf, kPassMax);
    g_settings.pass[kPassMax] = 0;
  }
  g_screen = g_return_screen;
  g_dirty = true;
}

// Playback buffer owned by UI so the speaker can finish reading it.
// 回放缓冲由界面持有，等扬声器读完再释放。
static int16_t* g_ui_play = nullptr;

static void releaseUiPlayIfIdle() {
  if (g_ui_play && !audioIsPlaying()) {
    free(g_ui_play);
    g_ui_play = nullptr;
  }
}

static bool startReplay(uint32_t id, bool use_draft_audio) {
  if (audioIsRecording()) {
    setStatus("录音和播放不能同时进行");
    return false;
  }
  audioStopPlayback();
  releaseUiPlayIfIdle();
  if (g_ui_play) {
    free(g_ui_play);
    g_ui_play = nullptr;
  }
  if (use_draft_audio && g_draft_has_new_audio && audioRecordedSamples() > 0) {
    return audioPlaySamples(audioRecordedData(), audioRecordedSamples());
  }
  size_t count = 0;
  if (!storeLoadWav(id, &g_ui_play, &count)) {
    setStatus("没有录音 / No recording");
    return false;
  }
  if (!audioPlaySamples(g_ui_play, count)) {
    free(g_ui_play);
    g_ui_play = nullptr;
    setStatus("播放失败 / Play failed");
    return false;
  }
  return true;
}

static uint32_t findDueReminder() {
  if (!clockReady() || audioIsRecording() || g_screen == ScreenClock) {
    return 0;
  }
  uint32_t best = 0;
  int64_t best_when = 0;
  for (int i = 0; i < storeCount(); ++i) {
    const ScheduleItem* item = storeItem(i);
    if (!item || !reminderDue(*item)) continue;
    int64_t when = itemMinutes(*item);
    if (best == 0 || when < best_when) {
      best = item->id;
      best_when = when;
    }
  }
  return best;
}

static void drawHome() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader("日程 Schedule");
  Btn clockBtn{W() - 360, 76, 160, 52};
  Btn wifiBtn{W() - 188, 76, 172, 52};
  drawBtn(clockBtn, "设时 Clock", 0x2A4A);
  drawBtn(wifiBtn, "网络 Wi-Fi", 0x2A4A);

  useFont(false);
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  if (!storeReady()) {
    M5.Display.drawString("存储不可用，日程无法保存 / Storage unavailable", 16, 84);
  } else {
    M5.Display.drawString("今天和之后 / Today and later。点一条可改、删、回放。", 16, 84);
  }

  int indices[kMaxItems];
  int n = storeUpcomingIndices(indices, kMaxItems, g_now_y, g_now_mo, g_now_d);
  const int row_h = 72;
  const int top = 140;
  const int visible = 6;
  if (g_home_page * visible >= n && g_home_page > 0) {
    g_home_page = 0;
  }
  int start = g_home_page * visible;
  for (int row = 0; row < visible; ++row) {
    int i = start + row;
    if (i >= n) break;
    const ScheduleItem* item = storeItem(indices[i]);
    if (!item) continue;
    int y = top + row * row_h;
    uint16_t bg = reminderDue(*item) ? 0x7800 : 0x2124;
    M5.Display.fillRoundRect(16, y, W() - 32, row_h - 8, 8, bg);
    char line[128];
    snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d  提前%u分  %s",
             item->year, item->month, item->day, item->hour, item->minute,
             item->lead_min, item->lang == LangZh ? "中文" : "EN");
    useFont(false);
    M5.Display.setTextDatum(top_left);
    M5.Display.setTextColor(TFT_WHITE, bg);
    M5.Display.drawString(line, 28, y + 8);
    useFont(true);
    M5.Display.drawString(item->title, 28, y + 32);
  }
  if (n == 0) {
    useFont(true);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(TFT_DARKGREY, TFT_BLACK);
    M5.Display.drawString("还没有日程  No items yet", W() / 2, 320);
  }

  Btn prev{16, H() - 150, 140, 56};
  Btn next{168, H() - 150, 140, 56};
  Btn rec{W() - 360, H() - 150, 344, 72};
  if (n > visible) {
    drawBtn(prev, "上一页 Prev", 0x3186);
    drawBtn(next, "下一页 Next", 0x3186);
  }
  drawBtn(rec, "录音 Record", 0xB000);
  drawStatusBar();
}

static void drawRecord() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader("录音 Record");
  useFont(true);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  M5.Display.drawString("说出安排，中文或英文都可以", W() / 2, 140);
  M5.Display.drawString("Speak in Chinese or English", W() / 2, 180);

  uint32_t elapsed = audioIsRecording() ? (audioRecordedSamples() * 1000 / kSampleRate) : 0;
  char t[48];
  snprintf(t, sizeof(t), "%lu.%01lu / 8.0 秒 sec",
           static_cast<unsigned long>(elapsed / 1000),
           static_cast<unsigned long>((elapsed / 100) % 10));
  M5.Display.drawString(t, W() / 2, 240);

  int level = audioRecordLevel();
  M5.Display.drawRect(160, 280, W() - 320, 36, TFT_WHITE);
  M5.Display.fillRect(162, 282, (W() - 324) * level / 100, 32, TFT_GREEN);

  useFont(false);
  M5.Display.setTextColor(TFT_ORANGE, TFT_BLACK);
  M5.Display.drawString("录音时扬声器关闭。Recording mutes the speaker.", W() / 2, 340);

  Btn stop{W() / 2 - 180, H() - 160, 360, 80};
  Btn cancel{24, H() - 160, 180, 80};
  drawBtn(cancel, "取消 Cancel", 0x4208);
  drawBtn(stop, audioIsRecording() ? "停止 Stop" : "完成 Done", 0xB000);
  drawStatusBar();
}

static void drawStepper(int x, int y, const char* label, const char* value) {
  useFont(false);
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  M5.Display.drawString(label, x, y);
  Btn minus{x, y + 24, 56, 52};
  Btn plus{x + 150, y + 24, 56, 52};
  drawBtn(minus, "-", 0x3186);
  drawBtn(plus, "+", 0x3186);
  useFont(true);
  M5.Display.setTextDatum(middle_center);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  M5.Display.drawString(value, x + 103, y + 50);
}

static void drawConfirm() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader(g_editing_existing ? "修改 Edit" : "确认 Confirm");
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d", g_draft.year);
  drawStepper(20, 76, "年 Year", buf);
  snprintf(buf, sizeof(buf), "%02d", g_draft.month);
  drawStepper(250, 76, "月 Month", buf);
  snprintf(buf, sizeof(buf), "%02d", g_draft.day);
  drawStepper(480, 76, "日 Day", buf);
  snprintf(buf, sizeof(buf), "%02d", g_draft.hour);
  drawStepper(710, 76, "时 Hour", buf);
  snprintf(buf, sizeof(buf), "%02d", g_draft.minute);
  drawStepper(940, 76, "分 Min", buf);

  useFont(false);
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  M5.Display.drawString("标题 Title（点下面修改 / tap to edit）", 20, 170);
  M5.Display.fillRoundRect(20, 196, W() - 40, 64, 8, 0x2124);
  useFont(true);
  M5.Display.setTextDatum(middle_left);
  M5.Display.setTextColor(TFT_WHITE, 0x2124);
  M5.Display.drawString(g_draft.title, 36, 228);

  snprintf(buf, sizeof(buf), "%u 分钟 min", g_draft.lead_min);
  drawStepper(20, 280, "提前提醒 Lead time", buf);
  Btn lang{280, 304, 200, 52};
  drawBtn(lang, g_draft.lang == LangZh ? "语言 中文" : "Lang EN", 0x2A4A);

  const char** phrases = g_draft.lang == LangZh ? kZhPhrases : kEnPhrases;
  for (int i = 0; i < 6; ++i) {
    Btn p{20 + (i % 6) * 206, 380, 196, 52};
    drawBtn(p, phrases[i], 0x1A49);
  }

  Btn replay{20, H() - 100, 220, 72};
  Btn cancel{260, H() - 100, 220, 72};
  Btn save{W() - 280, H() - 100, 260, 72};
  drawBtn(replay, "回放 Replay", 0x2A4A);
  drawBtn(cancel, "取消 Cancel", 0x4208);
  drawBtn(save, "保存 Save", 0x0480);
  drawStatusBar();
}

static void drawDetail() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader("条目 Item");
  const ScheduleItem* item = nullptr;
  int idx = storeFindById(g_detail_id);
  if (idx >= 0) item = storeItem(idx);
  if (!item) {
    useFont(true);
    M5.Display.setTextDatum(middle_center);
    M5.Display.drawString("条目不存在 / Missing item", W() / 2, H() / 2);
  } else {
    char line[96];
    snprintf(line, sizeof(line), "%04d-%02d-%02d  %02d:%02d", item->year, item->month, item->day, item->hour, item->minute);
    useFont(true);
    M5.Display.setTextDatum(top_left);
    M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
    M5.Display.drawString(line, 24, 90);
    M5.Display.drawString(item->title, 24, 140);
    snprintf(line, sizeof(line), "提前 %u 分钟 / %u min early    %s",
             item->lead_min, item->lead_min, item->lang == LangZh ? "中文" : "English");
    useFont(false);
    M5.Display.drawString(line, 24, 200);
  }
  Btn replay{24, H() - 110, 220, 76};
  Btn edit{260, H() - 110, 220, 76};
  Btn del{496, H() - 110, 220, 76};
  Btn back{W() - 250, H() - 110, 226, 76};
  drawBtn(replay, "回放 Replay", 0x2A4A);
  drawBtn(edit, "修改 Edit", 0x1A49);
  drawBtn(del, "删除 Delete", 0x7800);
  drawBtn(back, "返回 Back", 0x4208);
  drawStatusBar();
}

static int g_clk_y, g_clk_mo, g_clk_d, g_clk_h, g_clk_mi;

static void drawClock() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader("设时 Set clock");
  useFont(false);
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextColor(TFT_YELLOW, TFT_BLACK);
  M5.Display.drawString("手动设时必做。Manual set is required. 网络对时可选，失败也不影响提醒。", 20, 78);

  char buf[16];
  snprintf(buf, sizeof(buf), "%04d", g_clk_y);
  drawStepper(20, 120, "年 Year", buf);
  snprintf(buf, sizeof(buf), "%02d", g_clk_mo);
  drawStepper(250, 120, "月 Month", buf);
  snprintf(buf, sizeof(buf), "%02d", g_clk_d);
  drawStepper(480, 120, "日 Day", buf);
  snprintf(buf, sizeof(buf), "%02d", g_clk_h);
  drawStepper(710, 120, "时 Hour", buf);
  snprintf(buf, sizeof(buf), "%02d", g_clk_mi);
  drawStepper(940, 120, "分 Min", buf);

  snprintf(buf, sizeof(buf), "UTC%+d", g_settings.tz_hours);
  drawStepper(20, 230, "时区 Time zone（仅网络对时 / NTP only）", buf);

  Btn save{20, H() - 110, 280, 76};
  Btn wifi{320, H() - 110, 300, 76};
  Btn back{W() - 250, H() - 110, 226, 76};
  drawBtn(save, "保存时钟 Save", 0x0480);
  drawBtn(wifi, "可选对时 Sync", 0x2A4A);
  if (clockReady()) {
    drawBtn(back, "返回 Back", 0x4208);
  }
  drawStatusBar();
}

static void drawWifi() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader("网络 Wi-Fi");
  useFont(false);
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  M5.Display.drawString("可选。不填也能离线提醒。Optional. Offline reminders still work.", 20, 80);
  M5.Display.drawString(wifiSyncStatusZh(), 20, 110);
  M5.Display.drawString(wifiSyncStatusEn(), 20, 136);

  M5.Display.drawString("SSID", 20, 180);
  M5.Display.fillRoundRect(20, 206, W() - 40, 56, 8, 0x2124);
  useFont(true);
  M5.Display.setTextColor(TFT_WHITE, 0x2124);
  M5.Display.setTextDatum(middle_left);
  M5.Display.drawString(g_settings.ssid[0] ? g_settings.ssid : "(tap to edit)", 36, 234);

  useFont(false);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  M5.Display.setTextDatum(top_left);
  M5.Display.drawString("密码 Password", 20, 280);
  M5.Display.fillRoundRect(20, 306, W() - 40, 56, 8, 0x2124);
  char masked[kPassMax + 1];
  size_t plen = strlen(g_settings.pass);
  for (size_t i = 0; i < plen && i < kPassMax; ++i) masked[i] = '*';
  masked[plen] = 0;
  useFont(true);
  M5.Display.setTextColor(TFT_WHITE, 0x2124);
  M5.Display.setTextDatum(middle_left);
  M5.Display.drawString(plen ? masked : "(tap to edit)", 36, 334);

  Btn save{20, H() - 110, 260, 76};
  Btn sync{300, H() - 110, 280, 76};
  Btn back{W() - 250, H() - 110, 226, 76};
  drawBtn(save, "保存 Save", 0x0480);
  drawBtn(sync, "立即对时 Sync now", 0x2A4A);
  drawBtn(back, "返回 Back", 0x4208);
  drawStatusBar();
}

static const char* keyboardRow(int row) {
  static const char* kLower[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm,.?"};
  static const char* kUpper[] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM,.?"};
  static const char* kSymbol[] = {"1234567890", "!@#$%^&*()", "-_=+[]{}<>", ";:'\",.?/\\"};
  if (g_kb_symbols) {
    return kSymbol[row];
  }
  return g_kb_shift ? kUpper[row] : kLower[row];
}

static void drawKeyboard() {
  M5.Display.fillScreen(TFT_BLACK);
  drawHeader(g_kb_zh ? "中文输入 Pinyin" : "英文输入 English");
  M5.Display.fillRoundRect(16, 76, W() - 32, 56, 8, 0x2124);
  useFont(true);
  M5.Display.setTextDatum(middle_left);
  M5.Display.setTextColor(TFT_WHITE, 0x2124);
  char shown[120];
  if (g_kb_zh && g_pinyin[0]) {
    snprintf(shown, sizeof(shown), "%s  [%s]", g_kb_buf, g_pinyin);
  } else {
    snprintf(shown, sizeof(shown), "%s", g_kb_buf);
  }
  M5.Display.drawString(shown, 28, 104);

  if (g_kb_zh) {
    for (int i = 0; i < kCandidateSlots; ++i) {
      int idx = g_candidate_page * kCandidateSlots + i;
      Btn c{16 + i * 156, 144, 148, 52};
      if (idx < g_candidate_count) {
        drawBtn(c, g_candidates[idx], 0x2A4A);
      }
    }
    if (g_candidate_count > kCandidateSlots) {
      Btn more{16 + kCandidateSlots * 156, 144, 148, 52};
      drawBtn(more, "更多 More", 0x1A49);
    }
  }

  int y0 = g_kb_zh ? 210 : 160;
  for (int r = 0; r < 4; ++r) {
    const char* row = keyboardRow(r);
    int n = strlen(row);
    int bw = 108;
    int x0 = (W() - n * bw) / 2;
    for (int i = 0; i < n; ++i) {
      Btn k{x0 + i * bw, y0 + r * 70, bw - 8, 62};
      char lab[2] = {row[i], 0};
      drawBtn(k, lab, 0x3186);
    }
  }
  Btn lang{16, H() - 84, 140, 68};
  Btn shift{164, H() - 84, 120, 68};
  Btn sym{292, H() - 84, 120, 68};
  Btn space{420, H() - 84, 200, 68};
  Btn del{630, H() - 84, 160, 68};
  Btn ok{W() - 230, H() - 84, 214, 68};
  drawBtn(lang, g_kb_zh ? "EN" : "中文", 0x2A4A);
  if (!g_kb_zh) {
    drawBtn(shift, g_kb_shift ? "小写 abc" : "大写 ABC", 0x2A4A);
    drawBtn(sym, g_kb_symbols ? "字母 abc" : "符号 Sym", 0x2A4A);
  }
  drawBtn(space, "空格 Space", 0x3186);
  drawBtn(del, "删除 Del", 0x7800);
  drawBtn(ok, "完成 Done", 0x0480);
}

static void drawReminder() {
  M5.Display.fillScreen(0x4000);
  const ScheduleItem* item = nullptr;
  int idx = storeFindById(g_reminder_id);
  if (idx >= 0) item = storeItem(idx);
  useFont(true);
  M5.Display.setTextDatum(top_center);
  M5.Display.setTextColor(TFT_WHITE, 0x4000);
  M5.Display.drawString("提醒 Reminder", W() / 2, 40);
  if (item) {
    char line[64];
    snprintf(line, sizeof(line), "%04d-%02d-%02d  %02d:%02d", item->year, item->month, item->day, item->hour, item->minute);
    M5.Display.drawString(line, W() / 2, 120);
    M5.Display.drawString(item->title, W() / 2, 180);
    useFont(false);
    M5.Display.drawString(item->lang == LangZh ? "中文条目" : "English item", W() / 2, 240);
  }
  Btn replay{40, H() - 140, 280, 90};
  Btn edit{340, H() - 140, 280, 90};
  Btn dismiss{W() - 320, H() - 140, 280, 90};
  drawBtn(replay, "回放 Replay", 0x2A4A);
  drawBtn(edit, "修改 Edit", 0x1A49);
  drawBtn(dismiss, "关闭 Dismiss", 0x0480);
  drawStatusBar();
}

static void redraw() {
  switch (g_screen) {
    case ScreenHome: drawHome(); break;
    case ScreenRecord: drawRecord(); break;
    case ScreenConfirm: drawConfirm(); break;
    case ScreenDetail: drawDetail(); break;
    case ScreenClock: drawClock(); break;
    case ScreenWifi: drawWifi(); break;
    case ScreenKeyboard: drawKeyboard(); break;
    case ScreenReminder: drawReminder(); break;
  }
  g_dirty = false;
}

static void adjustClockField(int field, int delta) {
  if (field == 0) g_clk_y += delta;
  if (field == 1) g_clk_mo += delta;
  if (field == 2) g_clk_d += delta;
  if (field == 3) g_clk_h += delta;
  if (field == 4) g_clk_mi += delta;
  if (field == 5) {
    g_settings.tz_hours += delta;
    if (g_settings.tz_hours < -12) g_settings.tz_hours = 14;
    if (g_settings.tz_hours > 14) g_settings.tz_hours = -12;
  }
  if (g_clk_mo < 1) g_clk_mo = 12;
  if (g_clk_mo > 12) g_clk_mo = 1;
  int dim = daysInMonth(g_clk_y, g_clk_mo);
  if (g_clk_d < 1) g_clk_d = dim;
  if (g_clk_d > dim) g_clk_d = 1;
  if (g_clk_h < 0) g_clk_h = 23;
  if (g_clk_h > 23) g_clk_h = 0;
  if (g_clk_mi < 0) g_clk_mi = 59;
  if (g_clk_mi > 59) g_clk_mi = 0;
  if (g_clk_y < 2024) g_clk_y = 2024;
  if (g_clk_y > 2099) g_clk_y = 2099;
  g_dirty = true;
}

static void adjustDraftField(int field, int delta) {
  if (field == 0) g_draft.year += delta;
  if (field == 1) g_draft.month += delta;
  if (field == 2) g_draft.day += delta;
  if (field == 3) g_draft.hour += delta;
  if (field == 4) g_draft.minute += delta;
  if (field == 5) {
    int cur = 0;
    for (size_t i = 0; i < kLeadChoiceCount; ++i) {
      if (kLeadChoices[i] == g_draft.lead_min) cur = static_cast<int>(i);
    }
    cur += delta;
    if (cur < 0) cur = kLeadChoiceCount - 1;
    if (cur >= static_cast<int>(kLeadChoiceCount)) cur = 0;
    g_draft.lead_min = kLeadChoices[cur];
  }
  if (g_draft.month < 1) g_draft.month = 12;
  if (g_draft.month > 12) g_draft.month = 1;
  clampDraftDate();
  g_dirty = true;
}

static void saveDraft() {
  if (!g_draft_has_new_audio && !g_editing_existing) {
    setStatus("请先录音 / Record first");
    return;
  }
  const int16_t* samples = nullptr;
  size_t count = 0;
  if (g_draft_has_new_audio) {
    samples = audioRecordedData();
    count = audioRecordedSamples();
    if (!samples || count < kSampleRate / 5) {
      setStatus("录音太短 / Recording too short");
      return;
    }
  }
  g_draft.dismissed = 0;
  if (g_editing_existing && !g_draft_has_new_audio) {
    int idx = storeFindById(g_draft.id);
    if (idx >= 0) {
      g_draft.has_wav = storeItem(idx)->has_wav;
    }
  }
  if (!storeUpsert(g_draft, samples, count, !g_editing_existing)) {
    setStatus(storeReady() ? "保存失败，空间或条目已满" : "存储不可用 / Storage unavailable");
    return;
  }
  g_draft_has_new_audio = false;
  g_editing_existing = false;
  g_screen = ScreenHome;
  setStatus("已保存 / Saved");
}

static void handleTap(int x, int y) {
  if (g_screen == ScreenHome) {
    Btn clockBtn{W() - 360, 76, 160, 52};
    Btn wifiBtn{W() - 188, 76, 172, 52};
    Btn rec{W() - 360, H() - 150, 344, 72};
    Btn prev{16, H() - 150, 140, 56};
    Btn next{168, H() - 150, 140, 56};
    if (hit(clockBtn, x, y)) {
      refreshNow();
      g_clk_y = clockLooksValid() ? g_now_y : 2026;
      g_clk_mo = clockLooksValid() ? g_now_mo : 1;
      g_clk_d = clockLooksValid() ? g_now_d : 1;
      g_clk_h = clockLooksValid() ? g_now_h : 9;
      g_clk_mi = clockLooksValid() ? g_now_mi : 0;
      g_screen = ScreenClock;
      g_dirty = true;
      return;
    }
    if (hit(wifiBtn, x, y)) {
      g_screen = ScreenWifi;
      g_dirty = true;
      return;
    }
    if (hit(rec, x, y)) {
      if (!clockReady()) {
        setStatus("请先设时 / Set the clock first");
        return;
      }
      if (storeCount() >= kMaxItems) {
        setStatus("条目已满，请先删除");
        return;
      }
      if (!audioStartRecord()) {
        setStatus("无法开始录音");
        return;
      }
      g_screen = ScreenRecord;
      g_dirty = true;
      return;
    }
    int indices[kMaxItems];
    int n = storeUpcomingIndices(indices, kMaxItems, g_now_y, g_now_mo, g_now_d);
    if (n > 6 && hit(prev, x, y)) {
      if (g_home_page > 0) --g_home_page;
      g_dirty = true;
      return;
    }
    if (n > 6 && hit(next, x, y)) {
      if ((g_home_page + 1) * 6 < n) ++g_home_page;
      g_dirty = true;
      return;
    }
    const int top = 140;
    const int row_h = 72;
    for (int row = 0; row < 6; ++row) {
      int i = g_home_page * 6 + row;
      if (i >= n) break;
      Btn r{16, top + row * row_h, W() - 32, row_h - 8};
      if (hit(r, x, y)) {
        g_detail_id = storeItem(indices[i])->id;
        g_screen = ScreenDetail;
        g_dirty = true;
        return;
      }
    }
    return;
  }

  if (g_screen == ScreenRecord) {
    Btn stop{W() / 2 - 180, H() - 160, 360, 80};
    Btn cancel{24, H() - 160, 180, 80};
    if (hit(cancel, x, y)) {
      audioStopRecord();
      g_screen = ScreenHome;
      g_dirty = true;
      return;
    }
    if (hit(stop, x, y)) {
      audioStopRecord();
      if (audioRecordedSamples() < kSampleRate / 5) {
        setStatus("录音太短，请重录");
        g_screen = ScreenHome;
        g_dirty = true;
        return;
      }
      defaultDraftFromNow();
      g_draft_has_new_audio = true;
      g_editing_existing = false;
      g_screen = ScreenConfirm;
      g_dirty = true;
    }
    return;
  }

  if (g_screen == ScreenConfirm) {
    for (int field = 0; field < 5; ++field) {
      int x0 = 20 + field * 230;
      Btn minus{x0, 100, 56, 52};
      Btn plus{x0 + 150, 100, 56, 52};
      if (hit(minus, x, y)) { adjustDraftField(field, -1); return; }
      if (hit(plus, x, y)) { adjustDraftField(field, 1); return; }
    }
    Btn leadMinus{20, 304, 56, 52};
    Btn leadPlus{170, 304, 56, 52};
    if (hit(leadMinus, x, y)) { adjustDraftField(5, -1); return; }
    if (hit(leadPlus, x, y)) { adjustDraftField(5, 1); return; }
    Btn lang{280, 304, 200, 52};
    if (hit(lang, x, y)) {
      g_draft.lang = g_draft.lang == LangZh ? LangEn : LangZh;
      g_dirty = true;
      return;
    }
    Btn title{20, 196, W() - 40, 64};
    if (hit(title, x, y)) {
      openKeyboard(KbTitle, ScreenConfirm);
      return;
    }
    const char** phrases = g_draft.lang == LangZh ? kZhPhrases : kEnPhrases;
    for (int i = 0; i < 6; ++i) {
      Btn p{20 + i * 206, 380, 196, 52};
      if (hit(p, x, y)) {
        copyTitle(g_draft.title, sizeof(g_draft.title), phrases[i]);
        g_dirty = true;
        return;
      }
    }
    Btn replay{20, H() - 100, 220, 72};
    Btn cancel{260, H() - 100, 220, 72};
    Btn save{W() - 280, H() - 100, 260, 72};
    if (hit(replay, x, y)) {
      startReplay(g_draft.id, true);
      return;
    }
    if (hit(cancel, x, y)) {
      audioStopPlayback();
      g_draft_has_new_audio = false;
      g_screen = g_editing_existing ? ScreenDetail : ScreenHome;
      g_editing_existing = false;
      g_dirty = true;
      return;
    }
    if (hit(save, x, y)) {
      audioStopPlayback();
      saveDraft();
    }
    return;
  }

  if (g_screen == ScreenDetail) {
    Btn replay{24, H() - 110, 220, 76};
    Btn edit{260, H() - 110, 220, 76};
    Btn del{496, H() - 110, 220, 76};
    Btn back{W() - 250, H() - 110, 226, 76};
    if (hit(back, x, y)) {
      audioStopPlayback();
      g_screen = ScreenHome;
      g_dirty = true;
      return;
    }
    if (hit(replay, x, y)) {
      startReplay(g_detail_id, false);
      return;
    }
    if (hit(edit, x, y)) {
      int idx = storeFindById(g_detail_id);
      if (idx >= 0) {
        g_draft = *storeItem(idx);
        g_editing_existing = true;
        g_draft_has_new_audio = false;
        g_screen = ScreenConfirm;
        g_dirty = true;
      }
      return;
    }
    if (hit(del, x, y)) {
      audioStopPlayback();
      if (!storeDelete(g_detail_id)) {
        setStatus(storeReady() ? "删除失败 / Delete failed" : "存储不可用 / Storage unavailable");
        return;
      }
      g_screen = ScreenHome;
      setStatus("已删除 / Deleted");
    }
    return;
  }

  if (g_screen == ScreenClock) {
    for (int field = 0; field < 5; ++field) {
      int x0 = 20 + field * 230;
      Btn minus{x0, 144, 56, 52};
      Btn plus{x0 + 150, 144, 56, 52};
      if (hit(minus, x, y)) { adjustClockField(field, -1); return; }
      if (hit(plus, x, y)) { adjustClockField(field, 1); return; }
    }
    Btn tzMinus{20, 254, 56, 52};
    Btn tzPlus{170, 254, 56, 52};
    if (hit(tzMinus, x, y)) { adjustClockField(5, -1); return; }
    if (hit(tzPlus, x, y)) { adjustClockField(5, 1); return; }
    Btn save{20, H() - 110, 280, 76};
    Btn wifi{320, H() - 110, 300, 76};
    Btn back{W() - 250, H() - 110, 226, 76};
    if (hit(save, x, y)) {
      if (rtcWrite(g_clk_y, g_clk_mo, g_clk_d, g_clk_h, g_clk_mi, 0)) {
        g_settings.clock_ok = true;
        clockSettingsSave(g_settings);
        refreshNow();
        g_screen = ScreenHome;
        setStatus("时钟已保存 / Clock saved");
      } else {
        setStatus("时钟写入失败 / RTC write failed");
      }
      return;
    }
    if (hit(wifi, x, y)) {
      g_screen = ScreenWifi;
      g_dirty = true;
      return;
    }
    if (clockReady() && hit(back, x, y)) {
      g_screen = ScreenHome;
      g_dirty = true;
    }
    return;
  }

  if (g_screen == ScreenWifi) {
    Btn ssid{20, 206, W() - 40, 56};
    Btn pass{20, 306, W() - 40, 56};
    Btn save{20, H() - 110, 260, 76};
    Btn sync{300, H() - 110, 280, 76};
    Btn back{W() - 250, H() - 110, 226, 76};
    if (hit(ssid, x, y)) { openKeyboard(KbSsid, ScreenWifi); return; }
    if (hit(pass, x, y)) { openKeyboard(KbPass, ScreenWifi); return; }
    if (hit(save, x, y)) {
      clockSettingsSave(g_settings);
      setStatus("网络设置已保存");
      return;
    }
    if (hit(sync, x, y)) {
      clockSettingsSave(g_settings);
      wifiSyncBegin(g_settings);
      g_dirty = true;
      return;
    }
    if (hit(back, x, y)) {
      g_screen = clockReady() ? ScreenHome : ScreenClock;
      g_dirty = true;
    }
    return;
  }

  if (g_screen == ScreenKeyboard) {
    if (g_kb_zh) {
      for (int i = 0; i < kCandidateSlots; ++i) {
        int idx = g_candidate_page * kCandidateSlots + i;
        Btn c{16 + i * 156, 144, 148, 52};
        if (idx < g_candidate_count && hit(c, x, y)) {
          utf8Append(g_kb_buf, g_kb_target == KbTitle ? sizeof(g_draft.title) : sizeof(g_kb_buf), g_candidates[idx]);
          g_pinyin[0] = 0;
          rebuildCandidates();
          g_dirty = true;
          return;
        }
      }
      Btn more{16 + kCandidateSlots * 156, 144, 148, 52};
      if (g_candidate_count > kCandidateSlots && hit(more, x, y)) {
        int pages = (g_candidate_count + kCandidateSlots - 1) / kCandidateSlots;
        g_candidate_page = (g_candidate_page + 1) % pages;
        g_dirty = true;
        return;
      }
    }
    int y0 = g_kb_zh ? 210 : 160;
    for (int r = 0; r < 4; ++r) {
      const char* row = keyboardRow(r);
      int n = strlen(row);
      int bw = 108;
      int x0 = (W() - n * bw) / 2;
      for (int i = 0; i < n; ++i) {
        Btn k{x0 + i * bw, y0 + r * 70, bw - 8, 62};
        if (hit(k, x, y)) {
          char ch = row[i];
          if (g_kb_zh && ch >= 'a' && ch <= 'z') {
            size_t len = strlen(g_pinyin);
            if (len + 1 < sizeof(g_pinyin)) {
              g_pinyin[len] = ch;
              g_pinyin[len + 1] = 0;
              rebuildCandidates();
            }
          } else {
            char add[2] = {ch, 0};
            size_t cap = sizeof(g_kb_buf);
            if (g_kb_target == KbSsid) cap = kSsidMax + 1;
            if (g_kb_target == KbPass) cap = kPassMax + 1;
            utf8Append(g_kb_buf, cap, add);
          }
          g_dirty = true;
          return;
        }
      }
    }
    Btn lang{16, H() - 84, 140, 68};
    Btn shift{164, H() - 84, 120, 68};
    Btn sym{292, H() - 84, 120, 68};
    Btn space{420, H() - 84, 200, 68};
    Btn del{630, H() - 84, 160, 68};
    Btn ok{W() - 230, H() - 84, 214, 68};
    if (hit(lang, x, y) && g_kb_target == KbTitle) {
      g_kb_zh = !g_kb_zh;
      g_kb_shift = false;
      g_kb_symbols = false;
      g_pinyin[0] = 0;
      rebuildCandidates();
      g_dirty = true;
      return;
    }
    if (!g_kb_zh && hit(shift, x, y)) {
      g_kb_shift = !g_kb_shift;
      g_kb_symbols = false;
      g_dirty = true;
      return;
    }
    if (!g_kb_zh && hit(sym, x, y)) {
      g_kb_symbols = !g_kb_symbols;
      g_dirty = true;
      return;
    }
    if (hit(space, x, y)) {
      if (g_kb_zh && g_candidate_count > 0) {
        int first = g_candidate_page * kCandidateSlots;
        if (first >= g_candidate_count) first = 0;
        utf8Append(g_kb_buf, sizeof(g_draft.title), g_candidates[first]);
        g_pinyin[0] = 0;
        rebuildCandidates();
      } else {
        size_t cap = sizeof(g_kb_buf);
        if (g_kb_target == KbSsid) cap = kSsidMax + 1;
        if (g_kb_target == KbPass) cap = kPassMax + 1;
        utf8Append(g_kb_buf, cap, " ");
      }
      g_dirty = true;
      return;
    }
    if (hit(del, x, y)) {
      if (g_pinyin[0]) {
        size_t n = strlen(g_pinyin);
        g_pinyin[n - 1] = 0;
        rebuildCandidates();
      } else {
        utf8Backspace(g_kb_buf);
      }
      g_dirty = true;
      return;
    }
    if (hit(ok, x, y)) {
      commitKeyboard();
    }
    return;
  }

  if (g_screen == ScreenReminder) {
    Btn replay{40, H() - 140, 280, 90};
    Btn edit{340, H() - 140, 280, 90};
    Btn dismiss{W() - 320, H() - 140, 280, 90};
    if (hit(replay, x, y)) {
      audioStopPlayback();
      startReplay(g_reminder_id, false);
      return;
    }
    if (hit(edit, x, y)) {
      audioStopPlayback();
      int idx = storeFindById(g_reminder_id);
      if (idx >= 0) {
        g_draft = *storeItem(idx);
        g_detail_id = g_draft.id;
        g_editing_existing = true;
        g_draft_has_new_audio = false;
        g_reminder_id = 0;
        g_screen = ScreenConfirm;
        g_dirty = true;
      }
      return;
    }
    if (hit(dismiss, x, y)) {
      audioStopPlayback();
      int idx = storeFindById(g_reminder_id);
      if (idx >= 0) {
        ScheduleItem* item = storeMutable(idx);
        item->dismissed = 1;
        if (!storeSaveIndex()) {
          item->dismissed = 0;
          setStatus(storeReady() ? "关闭提醒失败 / Dismiss failed" : "存储不可用 / Storage unavailable");
          g_dirty = true;
          return;
        }
      }
      g_reminder_id = 0;
      g_screen = ScreenHome;
      g_dirty = true;
    }
  }
}

void uiBegin() {
  clockSettingsLoad(g_settings);
  refreshNow();
  if (!clockReady()) {
    g_clk_y = 2026;
    g_clk_mo = 12;
    g_clk_d = 18;
    g_clk_h = 9;
    g_clk_mi = 0;
    if (clockLooksValid()) {
      g_clk_y = g_now_y;
      g_clk_mo = g_now_mo;
      g_clk_d = g_now_d;
      g_clk_h = g_now_h;
      g_clk_mi = g_now_mi;
    }
    g_screen = ScreenClock;
  } else {
    g_screen = ScreenHome;
  }
  g_dirty = true;
}

void uiLoop() {
  refreshNow();
  releaseUiPlayIfIdle();

  if (wifiSyncJustApplied()) {
    clockSettingsLoad(g_settings);
    setStatus("网络对时完成 / Time synced");
  }
  static char last_wifi_zh[48] = {0};
  static char last_wifi_en[48] = {0};
  if (strcmp(last_wifi_zh, wifiSyncStatusZh()) != 0 || strcmp(last_wifi_en, wifiSyncStatusEn()) != 0) {
    strncpy(last_wifi_zh, wifiSyncStatusZh(), sizeof(last_wifi_zh) - 1);
    last_wifi_zh[sizeof(last_wifi_zh) - 1] = 0;
    strncpy(last_wifi_en, wifiSyncStatusEn(), sizeof(last_wifi_en) - 1);
    last_wifi_en[sizeof(last_wifi_en) - 1] = 0;
    if (g_screen == ScreenWifi) {
      g_dirty = true;
    }
  }

  if (g_screen == ScreenRecord && audioIsRecording()) {
    audioPollRecord();
    if (!audioIsRecording()) {
      if (audioRecordedSamples() < kSampleRate / 5) {
        setStatus("录音太短，请重录");
        g_screen = ScreenHome;
      } else {
        defaultDraftFromNow();
        g_draft_has_new_audio = true;
        g_editing_existing = false;
        g_screen = ScreenConfirm;
      }
    }
    static uint32_t last_meter = 0;
    if (millis() - last_meter > 120) {
      last_meter = millis();
      g_dirty = true;
    }
  }

  uint32_t due = findDueReminder();
  // Do not leave an unsaved confirmation when a reminder becomes due.
  // 确认页还没保存时，先不打断，避免丢掉刚录的内容。
  if (due != 0 && g_screen != ScreenReminder && g_screen != ScreenRecord &&
      g_screen != ScreenKeyboard && g_screen != ScreenConfirm) {
    g_reminder_id = due;
    g_screen = ScreenReminder;
    g_last_tone_ms = 0;
    g_dirty = true;
    M5.Display.setBrightness(220);
  }

  if (g_screen == ScreenReminder) {
    if (!audioIsPlaying() && (g_last_tone_ms == 0 || millis() - g_last_tone_ms >= kReminderToneGapMs)) {
      audioPlayTone(kReminderToneHz, kReminderToneMs);
      g_last_tone_ms = millis();
    }
  }

  auto touch = M5.Touch.getDetail();
  if (touch.wasClicked()) {
    handleTap(touch.x, touch.y);
  }

  if (millis() - g_last_clock_draw_ms >= 1000) {
    g_last_clock_draw_ms = millis();
    if (g_screen == ScreenHome || g_screen == ScreenReminder || g_screen == ScreenWifi) {
      g_dirty = true;
    }
  }
  if (g_status[0] && millis() >= g_status_until) {
    g_status[0] = 0;
    g_dirty = true;
  }
  if (g_dirty) {
    redraw();
  }
}
