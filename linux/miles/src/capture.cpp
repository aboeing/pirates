#include "capture.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <atomic>
#include <vector>

#include <SDL3/SDL.h>

namespace milescapture {
namespace {

const int WINDOW_MS = 50;
const double SILENT_DB = -60.0;
const double FLOOR_DB = -120.0;
// The PCM ring: 2^19 floats, 262144 frames (5.9 s at 44.1 kHz, 11.9 s at the game's 22050 Hz).
const uint64_t PCM_FLOATS = (uint64_t)1 << 19;
const uint64_t RECORDS = 256;  // 12.8 s of lines
// RIFF + fmt + fact + data header.
const long WAV_HEADER_BYTES = 56;
const Uint64 PATCH_EVERY_MS = 1000;

enum RecordKind { RECORD_LEVELS = 0, RECORD_DROPPED = 1, RECORD_LINES_DROPPED = 2 };

struct Record {
    int kind;
    int elapsed;
    uint64_t frame;  // the first frame of the window in the wav; for a drop, where in the wav it happened
    uint64_t dropped;  // frames (RECORD_DROPPED) or lines (RECORD_LINES_DROPPED) lost
    float rms;  // dBFS
    float peak;
    int voiceCount;  // in all
    int listed;
    Voice voices[MAX_VOICES];
};

struct State {
    int rate = 22050;
    int windowFrames = 1102;
    SnapshotFn snapshot = NULL;
    FILE* wav = NULL;
    FILE* levels = NULL;
    SDL_Thread* thread = NULL;
    std::atomic<bool> stop{false};

    std::vector<float> pcm;
    std::atomic<uint64_t> pcmHead{0};  // mixer thread writes
    std::atomic<uint64_t> pcmTail{0};  // writer thread writes
    std::vector<Record> records;
    std::atomic<uint64_t> recHead{0};
    std::atomic<uint64_t> recTail{0};

    // Mixer thread only.
    uint64_t acceptedFrames = 0;  // frames that went into the PCM ring: the wav's length so far
    uint64_t droppedFrames = 0;   // since the last RECORD_DROPPED
    uint64_t droppedLines = 0;    // since the last RECORD_LINES_DROPPED
    int windowCount = 0;
    uint64_t windowStart = 0;
    double sumSquares = 0.0;
    float peak = 0.0f;

    // Writer thread only.
    uint64_t wavFrames = 0;
};

std::atomic<State*> g_state{NULL};
std::atomic<int (*)(void)> g_clock{NULL};

void PutU32(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

void PutU16(unsigned char* p, uint16_t v) {
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

// The header with the sizes of frames frames: IEEE float (format 3), stereo, 32 bit.
void MakeHeader(unsigned char* h, int rate, uint64_t frames) {
    uint64_t dataBytes = frames * 8;
    if (dataBytes > 0xFFFFFFF0u - 48u) {
        dataBytes = 0xFFFFFFF0u - 48u;  // a RIFF's 4 GB limit
    }
    memset(h, 0, WAV_HEADER_BYTES);
    memcpy(h + 0, "RIFF", 4);
    PutU32(h + 4, (uint32_t)(48 + dataBytes));
    memcpy(h + 8, "WAVEfmt ", 8);
    PutU32(h + 16, 16);
    PutU16(h + 20, 3);
    PutU16(h + 22, 2);
    PutU32(h + 24, (uint32_t)rate);
    PutU32(h + 28, (uint32_t)rate * 8);
    PutU16(h + 32, 8);
    PutU16(h + 34, 32);
    memcpy(h + 36, "fact", 4);
    PutU32(h + 40, 4);
    PutU32(h + 44, (uint32_t)frames);
    memcpy(h + 48, "data", 4);
    PutU32(h + 52, (uint32_t)dataBytes);
}

// The sizes, in place: what a crash leaves is a file that plays up to the last patch.
void PatchHeader(State* s) {
    unsigned char h[WAV_HEADER_BYTES];
    MakeHeader(h, s->rate, s->wavFrames);
    fflush(s->wav);
    if (fseek(s->wav, 0, SEEK_SET) == 0) {
        fwrite(h, 1, sizeof(h), s->wav);
        fflush(s->wav);
        fseek(s->wav, 0, SEEK_END);
    }
}

void DrainPcm(State* s) {
    uint64_t tail = s->pcmTail.load(std::memory_order_relaxed);
    uint64_t head = s->pcmHead.load(std::memory_order_acquire);
    while (tail != head) {
        uint64_t index = tail & (PCM_FLOATS - 1);
        uint64_t count = head - tail;
        if (count > PCM_FLOATS - index) {
            count = PCM_FLOATS - index;
        }
        fwrite(s->pcm.data() + index, sizeof(float), (size_t)count, s->wav);
        s->wavFrames += count / 2;
        tail += count;
    }
    s->pcmTail.store(tail, std::memory_order_release);
}

const char* StateName(int state) {
    return state == VOICE_PLAYING ? "playing" : state == VOICE_PAUSED ? "paused" : "done";
}

void DrainRecords(State* s) {
    uint64_t tail = s->recTail.load(std::memory_order_relaxed);
    uint64_t head = s->recHead.load(std::memory_order_acquire);
    while (tail != head) {
        const Record& r = s->records[tail % RECORDS];
        if (r.kind == RECORD_LEVELS) {
            fprintf(s->levels, "elapsed=%d frame=%llu rms=%.1f peak=%.3f silent=%d voices=%d", r.elapsed,
                    (unsigned long long)r.frame, (double)r.rms, (double)r.peak, (double)r.rms < SILENT_DB ? 1 : 0,
                    r.voiceCount);
            for (int i = 0; i < r.listed; i++) {
                const Voice& v = r.voices[i];
                fprintf(s->levels, " {%s|pos=%llu|vol=%.3f|pan=%.2f|%s}", v.name[0] != 0 ? v.name : "?",
                        (unsigned long long)v.pos, (double)v.volume, (double)v.pan, StateName(v.state));
            }
            if (r.voiceCount > r.listed) {
                fprintf(s->levels, " +%d", r.voiceCount - r.listed);
            }
            fputc('\n', s->levels);
        } else if (r.kind == RECORD_DROPPED) {
            fprintf(s->levels, "elapsed=%d dropped=%llu frames at_frame=%llu (ring full: the wav is short by that)\n",
                    r.elapsed, (unsigned long long)r.dropped, (unsigned long long)r.frame);
        } else {
            fprintf(s->levels, "elapsed=%d dropped=%llu lines (ring full)\n", r.elapsed, (unsigned long long)r.dropped);
        }
        tail++;
    }
    s->recTail.store(tail, std::memory_order_release);
    fflush(s->levels);
}

int SDLCALL WriterMain(void* data) {
    State* s = (State*)data;
    Uint64 lastPatch = SDL_GetTicks();
    for (;;) {
        // Read before draining: whatever the mixer pushed before Stop is then in the final drain.
        bool stopping = s->stop.load(std::memory_order_acquire);
        DrainPcm(s);
        DrainRecords(s);
        Uint64 now = SDL_GetTicks();
        if (stopping || now - lastPatch >= PATCH_EVERY_MS) {
            PatchHeader(s);
            lastPatch = now;
        }
        if (stopping) {
            break;
        }
        SDL_Delay(10);
    }
    return 0;
}

// Mixer thread: the next slot of the record ring, or NULL when the writer is behind.
Record* NextRecord(State* s) {
    uint64_t head = s->recHead.load(std::memory_order_relaxed);
    if (head - s->recTail.load(std::memory_order_acquire) >= RECORDS) {
        return NULL;
    }
    return &s->records[head % RECORDS];
}

void PublishRecord(State* s) {
    s->recHead.store(s->recHead.load(std::memory_order_relaxed) + 1, std::memory_order_release);
}

int Now() {
    int (*clock)(void) = g_clock.load(std::memory_order_relaxed);
    return clock != NULL ? clock() : -1;
}

void CloseWindow(State* s) {
    double meanSquare = s->sumSquares / (2.0 * (double)s->windowCount);
    double db = meanSquare > 0.0 ? 10.0 * log10(meanSquare) : FLOOR_DB;
    if (db < FLOOR_DB) {
        db = FLOOR_DB;
    }
    int elapsed = Now();
    // The losses first, so the lines read in order.
    if (s->droppedFrames > 0 || s->droppedLines > 0) {
        Record* r = NextRecord(s);
        if (r != NULL) {
            r->kind = s->droppedFrames > 0 ? RECORD_DROPPED : RECORD_LINES_DROPPED;
            r->elapsed = elapsed;
            r->frame = s->acceptedFrames;
            r->dropped = s->droppedFrames > 0 ? s->droppedFrames : s->droppedLines;
            r->listed = 0;
            r->voiceCount = 0;
            if (s->droppedFrames > 0) {
                s->droppedFrames = 0;
            } else {
                s->droppedLines = 0;
            }
            PublishRecord(s);
        }
    }
    Record* r = NextRecord(s);
    if (r == NULL) {
        s->droppedLines++;
    } else {
        r->kind = RECORD_LEVELS;
        r->elapsed = elapsed;
        r->frame = s->windowStart;
        r->dropped = 0;
        r->rms = (float)db;
        r->peak = s->peak;
        r->voiceCount = 0;
        r->listed = 0;
        if (s->snapshot != NULL) {
            int total = 0;
            r->listed = s->snapshot(r->voices, MAX_VOICES, &total);
            r->voiceCount = total;
        }
        PublishRecord(s);
    }
    s->windowCount = 0;
    s->sumSquares = 0.0;
    s->peak = 0.0f;
}

}  // namespace

void SetClock(int (*clock)(void)) {
    g_clock.store(clock, std::memory_order_relaxed);
}

bool Start(const char* directory, int rate, SnapshotFn snapshot) {
    if (g_state.load(std::memory_order_acquire) != NULL) {
        return true;
    }
    if (rate <= 0) {
        return false;
    }
    // The game closes and reopens the driver; a later start carries on the same files (same rate assumed).
    static bool s_startedBefore = false;
    static int s_firstRate = 0;
    bool resume = s_startedBefore && rate == s_firstRate;
    char path[1024];
    State* s = new State;
    s->rate = rate;
    s->windowFrames = rate * WINDOW_MS / 1000;
    s->snapshot = snapshot;
    snprintf(path, sizeof(path), "%saudio-capture.wav", directory != NULL ? directory : "");
    s->wav = fopen(path, resume ? "r+b" : "wb");
    snprintf(path, sizeof(path), "%saudio-levels.log", directory != NULL ? directory : "");
    s->levels = fopen(path, resume ? "a" : "w");
    if (s->wav == NULL || s->levels == NULL) {
        if (s->wav != NULL) {
            fclose(s->wav);
        }
        if (s->levels != NULL) {
            fclose(s->levels);
        }
        delete s;
        return false;
    }
    s_startedBefore = true;
    s_firstRate = rate;
    if (resume) {
        fseek(s->wav, 0, SEEK_END);
        long size = ftell(s->wav);
        uint64_t frames = size > WAV_HEADER_BYTES ? (uint64_t)(size - WAV_HEADER_BYTES) / 8 : 0;
        s->wavFrames = frames;
        s->acceptedFrames = frames;
        fseek(s->wav, (long)(WAV_HEADER_BYTES + frames * 8), SEEK_SET);
        int (*clock)(void) = g_clock.load(std::memory_order_relaxed);
        fprintf(s->levels, "# driver reopened elapsed=%d frame=%llu\n", clock != NULL ? clock() : -1,
                (unsigned long long)frames);
    } else {
        unsigned char header[WAV_HEADER_BYTES];
        MakeHeader(header, rate, 0);
        fwrite(header, 1, sizeof(header), s->wav);
        fprintf(s->levels,
                "# rate=%d channels=2 format=float32 window_ms=%d; frame= is the window's first frame in "
                "audio-capture.wav; elapsed= is the game clock when the mixer finished the window (heard "
                "AIL_digital_latency later); voice pos= is source frames\n",
                rate, WINDOW_MS);
    }
    fflush(s->levels);
    s->pcm.assign((size_t)PCM_FLOATS, 0.0f);
    s->records.resize((size_t)RECORDS);
    s->thread = SDL_CreateThread(WriterMain, "audio-capture", s);
    if (s->thread == NULL) {
        fclose(s->wav);
        fclose(s->levels);
        delete s;
        return false;
    }
    g_state.store(s, std::memory_order_release);
    return true;
}

void Push(const float* stereo, int frames) {
    State* s = g_state.load(std::memory_order_acquire);
    if (s == NULL || frames <= 0) {
        return;
    }
    uint64_t head = s->pcmHead.load(std::memory_order_relaxed);
    uint64_t floats = (uint64_t)frames * 2;
    bool accepted = PCM_FLOATS - (head - s->pcmTail.load(std::memory_order_acquire)) >= floats;
    if (accepted) {
        for (uint64_t i = 0; i < floats;) {
            uint64_t index = (head + i) & (PCM_FLOATS - 1);
            uint64_t count = floats - i < PCM_FLOATS - index ? floats - i : PCM_FLOATS - index;
            memcpy(s->pcm.data() + index, stereo + i, (size_t)count * sizeof(float));
            i += count;
        }
        s->pcmHead.store(head + floats, std::memory_order_release);
    } else {
        s->droppedFrames += (uint64_t)frames;
    }
    for (int i = 0; i < frames; i++) {
        if (s->windowCount == 0) {
            s->windowStart = s->acceptedFrames + (accepted ? (uint64_t)i : 0);
        }
        float l = stereo[i * 2];
        float r = stereo[i * 2 + 1];
        s->sumSquares += (double)l * l + (double)r * r;
        float a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        if (a > s->peak) {
            s->peak = a;
        }
        if (++s->windowCount >= s->windowFrames) {
            // The window ends inside this block; the voices are read as the block leaves the mixer.
            CloseWindow(s);
        }
    }
    if (accepted) {
        s->acceptedFrames += (uint64_t)frames;
    }
}

void Stop() {
    State* s = g_state.exchange(NULL, std::memory_order_acq_rel);
    if (s == NULL) {
        return;
    }
    s->stop.store(true, std::memory_order_release);
    SDL_WaitThread(s->thread, NULL);
    fclose(s->wav);
    fclose(s->levels);
    delete s;
}

}  // namespace milescapture
