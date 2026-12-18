#include "board_includes.h"
#include "audio_io.h"

#include <string.h>

// M5Unified 0.3.x: Mic.record() returns true when the request is queued.
// The buffer is safe to read only after the release callback.
// M5Unified 0.3.x：record() 在请求入队后返回 true，缓冲要等释放回调后才能读。

static int16_t* g_record = nullptr;
static size_t g_recorded = 0;
static int16_t g_chunk[2][kRecordChunk];
static volatile bool g_chunk_ready[2] = {false, false};
static volatile bool g_chunk_busy[2] = {false, false};
static bool g_recording = false;
static uint32_t g_record_started_ms = 0;
static int g_level = 0;
static bool g_mic_cb_set = false;

static int16_t* g_play = nullptr;
static size_t g_play_count = 0;
static bool g_playing = false;

static int16_t* allocSamples(size_t count) {
  int16_t* p = static_cast<int16_t*>(heap_caps_malloc(count * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!p) {
    p = static_cast<int16_t*>(malloc(count * sizeof(int16_t)));
  }
  return p;
}

static void onMicRelease(void* /*args*/, void* data, size_t /*length*/) {
  for (int i = 0; i < 2; ++i) {
    if (data == g_chunk[i]) {
      g_chunk_busy[i] = false;
      g_chunk_ready[i] = true;
      return;
    }
  }
}

static void waitMicIdle() {
  uint32_t start = millis();
  while (M5.Mic.isRecording() && millis() - start < 500) {
    delay(1);
  }
}

static void waitSpeakerIdle() {
  uint32_t start = millis();
  while (M5.Speaker.isPlaying() && millis() - start < 300) {
    delay(1);
  }
}

void audioEnsureSpeaker() {
  if (M5.Mic.isRunning()) {
    waitMicIdle();
    M5.Mic.end();
  }
  g_mic_cb_set = false;
  if (!M5.Speaker.isRunning()) {
    M5.Speaker.begin();
  }
  M5.Speaker.setVolume(200);
}

static void ensureMic() {
  if (M5.Speaker.isRunning()) {
    waitSpeakerIdle();
    M5.Speaker.end();
  }
  if (!M5.Mic.isRunning()) {
    M5.Mic.begin();
  }
  if (!g_mic_cb_set) {
    M5.Mic.setBufferReleaseCallback(nullptr, onMicRelease);
    g_mic_cb_set = true;
  }
}

static void queueFreeChunks() {
  for (int i = 0; i < 2; ++i) {
    if (!g_chunk_busy[i] && !g_chunk_ready[i]) {
      if (M5.Mic.record(g_chunk[i], kRecordChunk, kSampleRate)) {
        g_chunk_busy[i] = true;
      }
    }
  }
}

static void appendReadyChunks() {
  for (int i = 0; i < 2; ++i) {
    if (!g_chunk_ready[i]) {
      continue;
    }
    if (g_recorded + kRecordChunk <= kMaxSamples) {
      memcpy(&g_record[g_recorded], g_chunk[i], kRecordChunk * sizeof(int16_t));
      int32_t peak = 0;
      for (size_t s = 0; s < kRecordChunk; ++s) {
        int32_t v = g_chunk[i][s];
        if (v < 0) v = -v;
        if (v > peak) peak = v;
      }
      g_level = static_cast<int>(peak / 328);
      if (g_level > 100) g_level = 100;
      g_recorded += kRecordChunk;
    }
    g_chunk_ready[i] = false;
  }
}

bool audioBegin() {
  if (!g_record) {
    g_record = allocSamples(kMaxSamples);
  }
  audioEnsureSpeaker();
  return g_record != nullptr;
}

void audioStopPlayback() {
  if (M5.Speaker.isRunning()) {
    M5.Speaker.stop();
    waitSpeakerIdle();
  }
  g_playing = false;
  g_play = nullptr;
  g_play_count = 0;
}

void audioStopAll() {
  if (g_recording) {
    audioStopRecord();
  }
  audioStopPlayback();
}

bool audioStartRecord() {
  if (!g_record || g_recording || g_playing) {
    return false;
  }
  audioStopPlayback();
  ensureMic();
  g_recorded = 0;
  g_level = 0;
  g_recording = true;
  g_record_started_ms = millis();
  g_chunk_ready[0] = false;
  g_chunk_ready[1] = false;
  g_chunk_busy[0] = false;
  g_chunk_busy[1] = false;
  memset(g_record, 0, kMaxSamples * sizeof(int16_t));
  queueFreeChunks();
  return true;
}

bool audioPollRecord() {
  if (!g_recording) {
    return false;
  }
  appendReadyChunks();
  if (millis() - g_record_started_ms >= kMaxRecordMs || g_recorded + kRecordChunk > kMaxSamples) {
    audioStopRecord();
    return false;
  }
  queueFreeChunks();
  return true;
}

void audioStopRecord() {
  if (!g_recording) {
    return;
  }
  waitMicIdle();
  appendReadyChunks();
  g_recording = false;
  g_chunk_ready[0] = false;
  g_chunk_ready[1] = false;
  g_chunk_busy[0] = false;
  g_chunk_busy[1] = false;
  if (M5.Mic.isRunning()) {
    M5.Mic.end();
  }
  g_mic_cb_set = false;
  audioEnsureSpeaker();
}

bool audioIsRecording() { return g_recording; }
size_t audioRecordedSamples() { return g_recorded; }
const int16_t* audioRecordedData() { return g_record; }
int audioRecordLevel() { return g_level; }

bool audioPlaySamples(const int16_t* samples, size_t count) {
  if (!samples || count == 0 || g_recording) {
    return false;
  }
  audioStopPlayback();
  audioEnsureSpeaker();
  g_play = const_cast<int16_t*>(samples);
  g_play_count = count;
  g_playing = M5.Speaker.playRaw(g_play, g_play_count, kSampleRate, false, 1, 0);
  return g_playing;
}

bool audioPlayWavFile(const char* path) {
  (void)path;
  return false;
}

bool audioIsPlaying() {
  if (!g_playing) {
    return false;
  }
  if (!M5.Speaker.isRunning() || !M5.Speaker.isPlaying()) {
    g_playing = false;
    g_play = nullptr;
    g_play_count = 0;
    return false;
  }
  return true;
}

void audioPlayTone(uint32_t freq_hz, uint32_t duration_ms) {
  if (g_recording || audioIsPlaying()) {
    return;
  }
  audioEnsureSpeaker();
  M5.Speaker.tone(freq_hz, duration_ms);
}
