#include "board_includes.h"
#include "audio_io.h"

#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

// M5Unified 0.3.x: Mic.record() returns true when the request is queued.
// The capture task finishes buffers in queue order and then calls the release callback.
// M5Unified 0.3.x：record() 入队后返回 true。采集任务按入队顺序填完缓冲，再调用释放回调。

static int16_t* g_record = nullptr;
static std::atomic<size_t> g_recorded{0};
static int16_t g_chunk[2][kRecordChunk];
static std::atomic<bool> g_chunk_busy[2];
static std::atomic<bool> g_accepting{false};
static std::atomic<bool> g_stopping{false};
static bool g_recording = false;
static uint32_t g_record_started_ms = 0;
static std::atomic<int> g_level{0};
static bool g_mic_cb_set = false;
static SemaphoreHandle_t g_record_mutex = nullptr;

static bool takeRecordMutex(TickType_t ticks) {
  return g_record_mutex && xSemaphoreTake(g_record_mutex, ticks) == pdTRUE;
}

static void giveRecordMutex() {
  if (g_record_mutex) {
    xSemaphoreGive(g_record_mutex);
  }
}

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

static int chunkIndex(void* data) {
  for (int i = 0; i < 2; ++i) {
    if (data == g_chunk[i]) {
      return i;
    }
  }
  return -1;
}

static void appendChunk(const int16_t* chunk) {
  size_t recorded = g_recorded.load(std::memory_order_relaxed);
  if (!g_record || recorded + kRecordChunk > kMaxSamples) {
    return;
  }
  memcpy(&g_record[recorded], chunk, kRecordChunk * sizeof(int16_t));
  int32_t peak = 0;
  for (size_t s = 0; s < kRecordChunk; ++s) {
    int32_t v = chunk[s];
    if (v < 0) v = -v;
    if (v > peak) peak = v;
  }
  int level = static_cast<int>(peak / 328);
  if (level > 100) level = 100;
  g_level.store(level, std::memory_order_relaxed);
  // Publish the sample count after the bytes are written.
  // 先写完采样，再发布已录长度。
  g_recorded.store(recorded + kRecordChunk, std::memory_order_release);
}

static bool queueChunk(int i) {
  // Mic.record() is also called from the capture callback. Serialize both tasks.
  // 采集回调和主循环都会调用 record()，这里把两次入队串起来。
  if (!takeRecordMutex(portMAX_DELAY)) {
    return false;
  }
  bool expected = false;
  if (!g_chunk_busy[i].compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    giveRecordMutex();
    return false;
  }
  if (!M5.Mic.record(g_chunk[i], kRecordChunk, kSampleRate)) {
    g_chunk_busy[i].store(false, std::memory_order_release);
    giveRecordMutex();
    return false;
  }
  giveRecordMutex();
  return true;
}

static void onMicRelease(void* /*args*/, void* data, size_t /*length*/) {
  int i = chunkIndex(data);
  if (i < 0) {
    return;
  }
  // Copy in completion order before this buffer is reused.
  // 按完成顺序立刻拷走，避免缓冲被再次使用后乱序。
  if (g_accepting.load(std::memory_order_acquire)) {
    appendChunk(g_chunk[i]);
  }
  // Keep the slot marked busy until requeue finishes, so Stop cannot
  // see the buffer as idle and call Mic.end() before the tail is copied.
  // 重新入队完成前保持占用，避免停止时误以为空闲并丢掉尾音。
  if (g_accepting.load(std::memory_order_acquire) && !g_stopping.load(std::memory_order_acquire)) {
    // Do not block the capture task for long. If the main loop holds the lock,
    // leave the slot free so audioPollRecord can queue it again.
    // 回调里不要久等。主循环若正占着锁，先放开这一格，留给下一轮补入队。
    if (takeRecordMutex(pdMS_TO_TICKS(4))) {
      bool queued = false;
      if (g_accepting.load(std::memory_order_acquire) && !g_stopping.load(std::memory_order_acquire)) {
        queued = M5.Mic.record(g_chunk[i], kRecordChunk, kSampleRate);
      }
      giveRecordMutex();
      if (queued) {
        return;
      }
    }
  }
  g_chunk_busy[i].store(false, std::memory_order_release);
}

static bool chunksIdle() {
  return !g_chunk_busy[0].load(std::memory_order_acquire) &&
         !g_chunk_busy[1].load(std::memory_order_acquire);
}

static void waitMicIdle() {
  uint32_t start = millis();
  while ((!chunksIdle() || M5.Mic.isRecording()) && millis() - start < 800) {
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

bool audioBegin() {
  if (!g_record_mutex) {
    g_record_mutex = xSemaphoreCreateMutex();
  }
  if (!g_record) {
    g_record = allocSamples(kMaxSamples);
  }
  g_chunk_busy[0].store(false);
  g_chunk_busy[1].store(false);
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
  g_recorded.store(0, std::memory_order_release);
  g_level.store(0, std::memory_order_relaxed);
  g_stopping.store(false, std::memory_order_release);
  g_accepting.store(true, std::memory_order_release);
  g_recording = true;
  g_record_started_ms = millis();
  g_chunk_busy[0].store(false, std::memory_order_release);
  g_chunk_busy[1].store(false, std::memory_order_release);
  memset(g_record, 0, kMaxSamples * sizeof(int16_t));
  queueChunk(0);
  queueChunk(1);
  return true;
}

bool audioPollRecord() {
  if (!g_recording) {
    return false;
  }
  size_t recorded = g_recorded.load(std::memory_order_acquire);
  if (millis() - g_record_started_ms >= kMaxRecordMs || recorded + kRecordChunk > kMaxSamples) {
    audioStopRecord();
    return false;
  }
  // If a callback could not requeue, the main loop can fill a free slot.
  // 如果回调没能重新入队，主循环可以补上。
  if (!g_stopping.load(std::memory_order_acquire)) {
    queueChunk(0);
    queueChunk(1);
  }
  return true;
}

void audioStopRecord() {
  if (!g_recording) {
    return;
  }
  // Stop requeueing, then wait until every queued buffer has been copied.
  // 先停止再入队，并等到已入队的缓冲都拷完。
  g_stopping.store(true, std::memory_order_release);
  waitMicIdle();
  g_accepting.store(false, std::memory_order_release);
  g_recording = false;
  takeRecordMutex(portMAX_DELAY);
  if (M5.Mic.isRunning()) {
    M5.Mic.end();
  }
  giveRecordMutex();
  g_mic_cb_set = false;
  audioEnsureSpeaker();
}

bool audioIsRecording() { return g_recording; }
size_t audioRecordedSamples() { return g_recorded.load(std::memory_order_acquire); }
const int16_t* audioRecordedData() { return g_record; }
int audioRecordLevel() { return g_level.load(std::memory_order_relaxed); }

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
