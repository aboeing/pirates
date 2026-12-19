// Debug capture of what the mixer produced (the game's [GoldMusic] AudioCapture): the final mix as audio-capture.wav
// and, every 50 ms of it, one line of levels and of the voices playing in audio-levels.log. The mixer thread only
// copies into lock-free rings; a writer thread owns the files.
#pragma once

#include <stdint.h>

namespace milescapture {

const int MAX_VOICES = 32;  // listed per line; the line says how many more there were
const int NAME_CHARS = 96;

enum VoiceState { VOICE_PLAYING = 0, VOICE_PAUSED = 1, VOICE_DONE = 2 };

struct Voice {
    char name[NAME_CHARS];
    uint64_t pos;  // the source frame the shim has for it
    float volume;
    float pan;
    int state;
};

// Fills up to max voices and -> how many there are in all (*total). Called on the mixer thread, at the end of a window.
typedef int (*SnapshotFn)(Voice* out, int max, int* total);

// The clock the lines' elapsed= is read from, on the mixer thread (the game's GetElapsedTimeMs). NULL: elapsed=-1.
void SetClock(int (*clock)(void));

// Opens directory + "audio-capture.wav" and "audio-levels.log" (overwritten) and starts the writer thread. directory
// ends in its separator or is empty. False when a file will not open.
bool Start(const char* directory, int rate, SnapshotFn snapshot);
// The mixed block (interleaved stereo float), on the mixer thread, after the mix and before the output takes it.
void Push(const float* stereo, int frames);
// Writes what is queued, patches the WAV header, closes the files. Only once the mixer thread no longer calls Push.
void Stop();

}  // namespace milescapture
