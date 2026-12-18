#pragma once

#include "config.h"
#include <stddef.h>
#include <stdint.h>

// Mic and speaker share the Tab5 codec path. Never record and play together.
// Tab5 的麦克风和扬声器不能同时工作，录音和播放必须错开。

bool audioBegin();
void audioStopAll();

bool audioStartRecord();
bool audioPollRecord();  // true while still recording and accepting samples
void audioStopRecord();
bool audioIsRecording();
size_t audioRecordedSamples();
const int16_t* audioRecordedData();
int audioRecordLevel();  // 0-100

bool audioPlaySamples(const int16_t* samples, size_t count);
bool audioIsPlaying();
void audioStopPlayback();

void audioPlayTone(uint32_t freq_hz, uint32_t duration_ms);
void audioEnsureSpeaker();
