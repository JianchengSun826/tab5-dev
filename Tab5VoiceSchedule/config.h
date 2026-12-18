#pragma once

#include <stddef.h>
#include <stdint.h>

// First-version limits. Internal flash only; no microSD required.
// 第一版上限。只用内部 Flash，不需要 microSD。
static constexpr uint32_t kSampleRate = 16000;
static constexpr uint32_t kMaxRecordMs = 8000;
static constexpr size_t kMaxSamples = (kSampleRate * kMaxRecordMs) / 1000;
static constexpr size_t kRecordChunk = 512;
static constexpr int kMaxItems = 10;
static constexpr size_t kTitleMaxBytes = 90;
static constexpr size_t kSsidMax = 32;
static constexpr size_t kPassMax = 63;
static constexpr int kDefaultLeadMin = 10;
static constexpr int kDefaultTzHours = 8;
static constexpr uint32_t kReminderToneHz = 1800;
static constexpr uint32_t kReminderToneMs = 180;
static constexpr uint32_t kReminderToneGapMs = 2200;
static constexpr uint32_t kWifiConnectTimeoutMs = 20000;
static constexpr uint32_t kNtpTimeoutMs = 15000;
static constexpr int kMinClockYear = 2024;

static const uint16_t kLeadChoices[] = {0, 5, 10, 15, 30, 60};
static constexpr size_t kLeadChoiceCount = sizeof(kLeadChoices) / sizeof(kLeadChoices[0]);

static constexpr const char* kIndexPath = "/schedule.idx";
static constexpr const char* kPrefsNs = "tabsched";
