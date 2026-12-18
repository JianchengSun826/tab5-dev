#pragma once

#include "config.h"
#include <Arduino.h>

enum ItemLang : uint8_t {
  LangZh = 0,
  LangEn = 1,
};

struct ScheduleItem {
  uint32_t id = 0;
  int16_t year = 2026;
  int8_t month = 1;
  int8_t day = 1;
  int8_t hour = 9;
  int8_t minute = 0;
  uint16_t lead_min = kDefaultLeadMin;
  uint8_t lang = LangZh;
  uint8_t dismissed = 0;
  uint8_t has_wav = 0;
  char title[kTitleMaxBytes + 1] = {0};
};

bool storeBegin();
bool storeReady();
size_t storeFreeBytes();
int storeCount();
const ScheduleItem* storeItem(int index);
ScheduleItem* storeMutable(int index);
int storeFindById(uint32_t id);
uint32_t storeNextId();
bool storeUpsert(const ScheduleItem& item, const int16_t* samples, size_t sample_count, bool create_new);
bool storeDelete(uint32_t id);
bool storeSaveIndex();
bool storeLoadWav(uint32_t id, int16_t** samples_out, size_t* count_out);
void storeSort();
int storeUpcomingIndices(int* out, int max_out, int today_year, int today_month, int today_day);
void wavPathFor(uint32_t id, char* out, size_t out_len);
int daysInMonth(int year, int month);
int64_t civilMinutes(int year, int month, int day, int hour, int minute);
bool titleHasCjk(const char* title);
void copyTitle(char* dst, size_t dst_len, const char* src);
