#pragma once

#include "config.h"
#include <Arduino.h>

struct ClockSettings {
  char ssid[kSsidMax + 1] = {0};
  char pass[kPassMax + 1] = {0};
  int8_t tz_hours = kDefaultTzHours;
  bool clock_ok = false;
};

bool clockSettingsLoad(ClockSettings& settings);
bool clockSettingsSave(const ClockSettings& settings);

bool rtcRead(int& year, int& month, int& day, int& hour, int& minute, int& second);
bool rtcWrite(int year, int month, int day, int hour, int minute, int second);
bool clockLooksValid();

void wifiSyncBegin(const ClockSettings& settings);
void wifiSyncPoll();
void wifiSyncCancel();
bool wifiSyncBusy();
const char* wifiSyncStatusZh();
const char* wifiSyncStatusEn();
bool wifiSyncJustApplied();
