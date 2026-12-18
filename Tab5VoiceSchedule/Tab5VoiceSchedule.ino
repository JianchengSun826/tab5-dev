// Tab5 voice schedule assistant, first version.
// Tab5 语音日程助手第一版。
//
// Record on the device, then confirm date, time, title, and lead time on screen.
// 先在本机录音，再在屏幕上确认日期、时间、标题和提前提醒时间。
// No speech-to-text, no cloud speech, no Apple Calendar, no microSD requirement.
// 这一版不做语音转文字，不接云语音，不同步 Apple 日历，也不要求存储卡。

#include "board_includes.h"
#include "app_ui.h"
#include "audio_io.h"
#include "schedule_store.h"
#include "wifi_clock.h"

void setup() {
  Serial.begin(115200);
  auto cfg = M5.config();
  M5.begin(cfg);

  if (M5.Display.width() < M5.Display.height()) {
    M5.Display.setRotation(1);
  }
  M5.Display.setBrightness(160);
  M5.Display.setFont(&fonts::efontCN_24);
  M5.Display.setTextWrap(false, false);

  if (!storeBegin()) {
    Serial.println("LittleFS mount failed");
  }
  if (!audioBegin()) {
    Serial.println("Audio buffer alloc failed");
  }

  ClockSettings settings;
  clockSettingsLoad(settings);
  // Optional sync. Offline reminders do not wait for this.
  // 可选对时。本地提醒不等待这一步。
  if (settings.ssid[0] != 0) {
    wifiSyncBegin(settings);
  }

  uiBegin();
}

void loop() {
  M5.update();
  wifiSyncPoll();
  uiLoop();
}
