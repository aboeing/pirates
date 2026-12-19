#include "audio/GoldMusicRender.h"

#if defined(PIRATES_MODERN)

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#if defined(min)
#undef min
#endif
#if defined(max)
#undef max
#endif

#define TSF_IMPLEMENTATION
#include "../../third_party/tinysoundfont/tsf.h"
#define TML_IMPLEMENTATION
#include "../../third_party/tinysoundfont/tml.h"
#include "../../third_party/pir2mid/pir2mid.cpp"

#include "audio/GoldMusic.h"

static const int kGoldRenderRate = 44100;
// Level of every rendered tune: the MIDI files' own levels differ by 20 dB (JAILTUNE is a quiet solo guitar).
static const float kGoldRenderRms = 0.126f;   // -18 dBFS
static const float kGoldRenderPeak = 0.891f;  // -1 dBFS
static const double kGoldRenderTailMs = 3000.0;

static tsf* s_bank = NULL;
static std::vector<pir2mid::Song> s_driverSongs;
static std::atomic<int> s_finished(0);
static std::atomic<bool> s_busy(false);

static bool GoldReadFile(const char* path, std::vector<uint8_t>* out) {
    FILE* file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    bool ok = size > 0;
    if (ok) {
        out->resize((size_t)size);
        ok = fread(out->data(), 1, (size_t)size, file) == (size_t)size;
    }
    fclose(file);
    return ok;
}

static void GoldPut32(FILE* file, unsigned int v) {
    unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)};
    fwrite(b, 1, 4, file);
}

static void GoldPut16(FILE* file, unsigned int v) {
    unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)};
    fwrite(b, 1, 2, file);
}

// Written under a temporary name and renamed, so the game never opens a half-written file.
static bool GoldWriteWav(const char* path, const std::vector<float>& pcm, float gain) {
    std::string temp = std::string(path) + ".tmp";
    FILE* file = fopen(temp.c_str(), "wb");
    if (file == NULL) {
        return false;
    }
    unsigned int dataBytes = (unsigned int)(pcm.size() * 2);
    fwrite("RIFF", 1, 4, file);
    GoldPut32(file, 36 + dataBytes);
    fwrite("WAVEfmt ", 1, 8, file);
    GoldPut32(file, 16);
    GoldPut16(file, 1);
    GoldPut16(file, 2);
    GoldPut32(file, kGoldRenderRate);
    GoldPut32(file, kGoldRenderRate * 4);
    GoldPut16(file, 4);
    GoldPut16(file, 16);
    fwrite("data", 1, 4, file);
    GoldPut32(file, dataBytes);
    std::vector<int16_t> out(pcm.size());
    for (size_t i = 0; i < pcm.size(); ++i) {
        float v = pcm[i] * gain * 32767.0f;
        out[i] = (int16_t)(v > 32767.0f ? 32767.0f : v < -32768.0f ? -32768.0f : v);
    }
    bool ok = fwrite(out.data(), sizeof(int16_t), out.size(), file) == out.size();
    ok = fclose(file) == 0 && ok;
    std::error_code error;
    if (ok) {
        std::filesystem::remove(path, error);
        std::filesystem::rename(temp, path, error);
        ok = !error;
    }
    if (!ok) {
        std::filesystem::remove(temp, error);
    }
    return ok;
}

static bool GoldRenderOne(const GoldRenderJob& job, std::string* error) {
    std::vector<uint8_t> fileData;
    const uint8_t* midi = NULL;
    size_t midiSize = 0;
    if (job.midi[0] != '\0') {
        if (!GoldReadFile(job.midi, &fileData)) {
            *error = "cannot read the MIDI file";
            return false;
        }
        midi = fileData.data();
        midiSize = fileData.size();
    } else {
        for (const pir2mid::Song& song : s_driverSongs) {
            if (song.name == job.name) {
                midi = song.midi.data();
                midiSize = song.midi.size();
                break;
            }
        }
        if (midi == NULL) {
            *error = "the driver has no such song";
            return false;
        }
    }
    tml_message* first = tml_load_memory(midi, (int)midiSize);
    if (first == NULL) {
        *error = "not a MIDI file";
        return false;
    }
    // A copy per tune: it shares the bank's samples and starts with no voice or channel state left from the last one.
    tsf* synth = tsf_copy(s_bank);
    if (synth == NULL) {
        tml_free(first);
        *error = "out of memory";
        return false;
    }
    tsf_set_output(synth, TSF_STEREO_INTERLEAVED, kGoldRenderRate, 0.0f);
    tsf_channel_set_presetnumber(synth, 9, 0, 1);
    double endMs = 0.0;
    for (tml_message* m = first; m != NULL; m = m->next) {
        if (m->time > endMs) {
            endMs = m->time;
        }
    }
    endMs += kGoldRenderTailMs;
    std::vector<float> pcm;
    pcm.reserve((size_t)(endMs / 1000.0 * kGoldRenderRate) * 2 + 4096);
    float block[TSF_RENDER_EFFECTSAMPLEBLOCK * 2];
    double ms = 0.0;
    tml_message* msg = first;
    while (ms < endMs) {
        ms += TSF_RENDER_EFFECTSAMPLEBLOCK * (1000.0 / kGoldRenderRate);
        for (; msg != NULL && ms >= msg->time; msg = msg->next) {
            switch (msg->type) {
                case TML_PROGRAM_CHANGE:
                    tsf_channel_set_presetnumber(synth, msg->channel, msg->program, msg->channel == 9);
                    break;
                case TML_NOTE_ON:
                    tsf_channel_note_on(synth, msg->channel, msg->key, msg->velocity / 127.0f);
                    break;
                case TML_NOTE_OFF:
                    tsf_channel_note_off(synth, msg->channel, msg->key);
                    break;
                case TML_PITCH_BEND:
                    tsf_channel_set_pitchwheel(synth, msg->channel, msg->pitch_bend);
                    break;
                case TML_CONTROL_CHANGE:
                    tsf_channel_midi_control(synth, msg->channel, msg->control, msg->control_value);
                    break;
            }
        }
        tsf_render_float(synth, block, TSF_RENDER_EFFECTSAMPLEBLOCK, 0);
        pcm.insert(pcm.end(), block, block + TSF_RENDER_EFFECTSAMPLEBLOCK * 2);
    }
    tsf_close(synth);
    tml_free(first);
    double sum = 0.0;
    float peak = 0.0f;
    for (float v : pcm) {
        sum += (double)v * v;
        float a = fabsf(v);
        if (a > peak) {
            peak = a;
        }
    }
    float rms = pcm.empty() ? 0.0f : (float)sqrt(sum / (double)pcm.size());
    float gain = rms > 0.0f ? kGoldRenderRms / rms : 1.0f;
    if (peak * gain > kGoldRenderPeak) {
        gain = kGoldRenderPeak / peak;
    }
    if (!GoldWriteWav(job.wav, pcm, gain)) {
        *error = "cannot write the WAV file";
        return false;
    }
    GoldMusicLog("render-done", "name=%s seconds=%.1f gainDb=%.1f file=%s", job.name,
                 pcm.size() / 2.0 / kGoldRenderRate, 20.0 * log10(gain > 0.0f ? gain : 1e-6f), job.wav);
    return true;
}

static void GoldRenderRun(const GoldRenderJob& job) {
    std::string error;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    if (!GoldRenderOne(job, &error)) {
        GoldMusicLog("render-fail", "name=%s why=%s file=%s", job.name, error.c_str(), job.wav);
    } else {
        long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        GoldMusicLog("render-time", "name=%s ms=%lld", job.name, ms);
    }
    s_finished.fetch_add(1);
}

bool GoldRenderStart(const GoldRenderJob* jobs, int count, bool firstNow, const char* bankPath,
                     const char* driverPath, const char* cacheDir) {
    if (count <= 0 || s_busy.load()) {
        return false;
    }
    if (s_bank == NULL) {
        std::vector<uint8_t> bank;
        if (!GoldReadFile(bankPath, &bank) || (s_bank = tsf_load_memory(bank.data(), (int)bank.size())) == NULL) {
            GoldMusicLog("render-fail", "why=no SoundFont bank=%s", bankPath);
            return false;
        }
    }
    if (driverPath != NULL && driverPath[0] != '\0' && s_driverSongs.empty()) {
        std::vector<uint8_t> driver;
        std::string error;
        pir2mid::Options options;
        if (!GoldReadFile(driverPath, &driver) ||
            !pir2mid::ConvertDriver(driver.data(), driver.size(), options, &s_driverSongs, &error)) {
            GoldMusicLog("render-fail", "why=driver %s driver=%s", error.c_str(), driverPath);
            s_driverSongs.clear();
        }
    }
    std::error_code error;
    std::filesystem::create_directories(cacheDir, error);
    s_busy.store(true);
    int first = 0;
    if (firstNow) {
        GoldRenderRun(jobs[0]);
        first = 1;
    }
    std::vector<GoldRenderJob> rest(jobs + first, jobs + count);
    if (rest.empty()) {
        s_busy.store(false);
        return true;
    }
    std::thread([rest]() {
        for (const GoldRenderJob& job : rest) {
            GoldRenderRun(job);
        }
        s_busy.store(false);
    }).detach();
    return true;
}

int GoldRenderFinished(void) {
    return s_finished.load();
}

bool GoldRenderBusy(void) {
    return s_busy.load();
}

#endif
