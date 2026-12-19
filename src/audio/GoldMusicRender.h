#ifndef AUDIO_GOLDMUSICRENDER_H
#define AUDIO_GOLDMUSICRENDER_H

#if defined(PIRATES_MODERN)

// Gold's tunes the player has only as MIDI, rendered once to WAV: their own .mid files, or the songs pir2mid reads
// out of the DOS game's RSOUND.PIR / ASOUND.PIR. TinySoundFont plays them with a General MIDI SoundFont.

static const int GOLD_RENDER_PATH = 512;

struct GoldRenderJob {
    char name[32];                // TITLE, TAVERN1 ...
    char midi[GOLD_RENDER_PATH];  // the player's .mid; empty: the driver's song of that name
    char wav[GOLD_RENDER_PATH];   // the file to write
};

// Renders jobs[0] before returning when firstNow is set (the title, so it can start), the rest on a worker thread.
// False when nothing could start: no SoundFont, an unreadable driver, or a render already running.
bool GoldRenderStart(const GoldRenderJob* jobs, int count, bool firstNow, const char* bankPath,
                     const char* driverPath, const char* cacheDir);
// How many jobs have finished, written or failed; it only grows, so a change means files to look for again.
int GoldRenderFinished(void);
bool GoldRenderBusy(void);

#endif

#endif
