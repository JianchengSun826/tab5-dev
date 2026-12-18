#include "board_includes.h"
#include "schedule_store.h"
#include "wifi_clock.h"

#include <WiFi.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static Preferences g_prefs;
static ClockSettings g_active;
static uint32_t g_sync_started = 0;
static bool g_busy = false;
static bool g_just_applied = false;
static char g_status_zh[48] = "未联网";
static char g_status_en[48] = "Offline";

enum SyncPhase { SyncIdle, SyncConnecting, SyncNtp };
static SyncPhase g_phase = SyncIdle;

bool clockSettingsLoad(ClockSettings& settings) {
  g_prefs.begin(kPrefsNs, true);
  String ssid = g_prefs.getString("ssid", "");
  String pass = g_prefs.getString("pass", "");
  settings.tz_hours = static_cast<int8_t>(g_prefs.getChar("tz", kDefaultTzHours));
  settings.clock_ok = g_prefs.getBool("clock_ok", false);
  g_prefs.end();
  strncpy(settings.ssid, ssid.c_str(), kSsidMax);
  settings.ssid[kSsidMax] = 0;
  strncpy(settings.pass, pass.c_str(), kPassMax);
  settings.pass[kPassMax] = 0;
  if (settings.tz_hours < -12) settings.tz_hours = -12;
  if (settings.tz_hours > 14) settings.tz_hours = 14;
  return true;
}

bool clockSettingsSave(const ClockSettings& settings) {
  g_prefs.begin(kPrefsNs, false);
  g_prefs.putString("ssid", settings.ssid);
  g_prefs.putString("pass", settings.pass);
  g_prefs.putChar("tz", settings.tz_hours);
  g_prefs.putBool("clock_ok", settings.clock_ok);
  g_prefs.end();
  return true;
}

bool rtcRead(int& year, int& month, int& day, int& hour, int& minute, int& second) {
  if (!M5.Rtc.isEnabled()) {
    return false;
  }
  auto dt = M5.Rtc.getDateTime();
  if (!dt.isValid()) {
    return false;
  }
  year = dt.date.year;
  month = dt.date.month;
  day = dt.date.date;
  hour = dt.time.hours;
  minute = dt.time.minutes;
  second = dt.time.seconds;
  return true;
}

bool rtcWrite(int year, int month, int day, int hour, int minute, int second) {
  if (!M5.Rtc.isEnabled()) {
    return false;
  }
  m5::rtc_datetime_t dt;
  dt.date.year = year;
  dt.date.month = month;
  dt.date.date = day;
  dt.date.weekDay = -1;
  dt.time.hours = hour;
  dt.time.minutes = minute;
  dt.time.seconds = second;
  return M5.Rtc.setDateTime(dt);
}

bool clockLooksValid() {
  int y, mo, d, h, mi, s;
  if (!rtcRead(y, mo, d, h, mi, s)) {
    return false;
  }
  return y >= kMinClockYear && mo >= 1 && mo <= 12 && d >= 1 && d <= daysInMonth(y, mo);
}

static void setStatus(const char* zh, const char* en) {
  strncpy(g_status_zh, zh, sizeof(g_status_zh) - 1);
  g_status_zh[sizeof(g_status_zh) - 1] = 0;
  strncpy(g_status_en, en, sizeof(g_status_en) - 1);
  g_status_en[sizeof(g_status_en) - 1] = 0;
}

void wifiSyncCancel() {
  if (g_busy) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  g_busy = false;
  g_phase = SyncIdle;
  setStatus("未联网", "Offline");
}

void wifiSyncBegin(const ClockSettings& settings) {
  g_just_applied = false;
  if (settings.ssid[0] == 0) {
    setStatus("未填写网络，继续离线", "No Wi-Fi saved, staying offline");
    return;
  }
  g_active = settings;
  wifiSyncCancel();
  // Non-blocking: local reminders keep running if this fails.
  // 不阻塞：即使对时失败，本地提醒仍然可用。
  WiFi.mode(WIFI_STA);
  WiFi.begin(g_active.ssid, g_active.pass);
  g_busy = true;
  g_phase = SyncConnecting;
  g_sync_started = millis();
  setStatus("正在连接 Wi-Fi", "Connecting Wi-Fi");
}

void wifiSyncPoll() {
  g_just_applied = false;
  if (!g_busy) {
    return;
  }
  if (g_phase == SyncConnecting) {
    if (WiFi.status() == WL_CONNECTED) {
      char tz[16];
      // POSIX TZ sign is inverted: UTC+8 is written as UTC-8.
      snprintf(tz, sizeof(tz), "UTC%+d", -static_cast<int>(g_active.tz_hours));
      configTzTime(tz, "pool.ntp.org", "time.nist.gov");
      g_phase = SyncNtp;
      g_sync_started = millis();
      setStatus("已联网，正在对时", "Online, syncing time");
      return;
    }
    if (millis() - g_sync_started > kWifiConnectTimeoutMs) {
      wifiSyncCancel();
      setStatus("联网失败，继续离线", "Wi-Fi failed, staying offline");
    }
    return;
  }
  if (g_phase == SyncNtp) {
    time_t now = time(nullptr);
    if (now > 1700000000) {
      struct tm local_tm;
      localtime_r(&now, &local_tm);
      if (rtcWrite(local_tm.tm_year + 1900, local_tm.tm_mon + 1, local_tm.tm_mday,
                   local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec)) {
        // Save only clock_ok. Do not write back the SSID snapshot from sync start.
        // 只记下时钟已对准，不要把开始对时时的旧网络设置写回去。
        ClockSettings latest;
        clockSettingsLoad(latest);
        latest.clock_ok = true;
        clockSettingsSave(latest);
        g_just_applied = true;
        setStatus("网络对时完成", "Network time synced");
      } else {
        setStatus("对时写入失败", "Could not write RTC");
      }
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      g_busy = false;
      g_phase = SyncIdle;
      return;
    }
    if (millis() - g_sync_started > kNtpTimeoutMs) {
      wifiSyncCancel();
      setStatus("对时超时，继续离线", "Time sync timed out");
    }
  }
}

bool wifiSyncBusy() { return g_busy; }
const char* wifiSyncStatusZh() { return g_status_zh; }
const char* wifiSyncStatusEn() { return g_status_en; }
bool wifiSyncJustApplied() { return g_just_applied; }
