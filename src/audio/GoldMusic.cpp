#include "audio/GoldMusic.h"

#if defined(PIRATES_MODERN)

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "audio/AudioControl.h"
#include "audio/AudioDefines.h"
#include "audio/AudioScripts.h"
#include "audio/GameAudio.h"
#include "audio/GoldMusicRender.h"
#include "audio/Sound.h"
#include "core/FileStream.h"
#include "core/IniFile.h"
#include "core/String.h"
#include "game/GameGlobals.h"
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
#include <miles_ext.h>
#endif

// Gold Music. Design notes: docs/features/gold_music.md.

// Gold by default: Config.ini's [GoldMusic] GoldMusic = 0 turns it off.
int g_goldMusic = 1;
bool g_bGoldMusicTrace = false;
// Off by default: the capture of the mix (GoldMusicAudioCaptureStart) writes about 10 MB a minute.
int g_audioCapture = 0;
// [GoldMusic] GainDb: dB at the output, applied to every Gold file; 0 leaves the files as they are.
static float s_goldMusicGainDb = 0.0f;
float g_goldMusicGain = 1.0f;

static const int GOLD_PATH_MAX = 512;

// [GoldMusic] GoldMusicDir. A slot is bare track names, space separated; the extension is added on lookup.
static char s_goldMusicDir[GOLD_PATH_MAX] = "GoldMusic";

static const int GOLD_SLOT_TRACKS = 8;
static const int GOLD_RESTART_DEBOUNCE_MS = 1000;
static const int GOLD_SLOT_STRING = 256;

// The title phase and the retirement screen both reuse the town theme's cue, so each is a phase-only row.
enum { GOLD_PHASE_NORMAL = 0, GOLD_PHASE_TITLE = 1, GOLD_PHASE_ENDGAME = 2 };

struct GoldSlotDef {
    const char* name;       // the [GoldMusic] key
    int script;             // the cue (eScript2D) this slot stands in for
    const char* defaults;   // used when the key is absent from Config.ini
    int phase;              // GOLD_PHASE_*: answers only while that phase is on (normal = outside title and endgame)
    bool cycles;            // true: round robin through the tracks; false: always the first
    int context;            // eGoldContext: non-zero makes this a context row (answers only while that context is on)
};

// Main_Music appears twice: the loading screen reuses the town theme's cue for the title.
static const GoldSlotDef kSlots[] = {
    {"Title", S2D_Carib_Town_Main_Music, "TITLE", GOLD_PHASE_TITLE, false, GOLD_CTX_None},
    {"TownMain", S2D_Carib_Town_Main_Music, "VISTOWN1 VISTOWN2", GOLD_PHASE_NORMAL, true, GOLD_CTX_None},
    {"TownTavern", S2D_Carib_Town_Tavern_Music, "TAVERN1 TAVERN2 TAVERN3 TAVERN4", GOLD_PHASE_NORMAL, true,
     GOLD_CTX_None},
    {"TownGovMansion", S2D_Carib_Town_GovMansion_Music, "GOVFREND", GOLD_PHASE_NORMAL, true, GOLD_CTX_None},
    {"TownMerchant", S2D_Carib_Town_Merchant_Music, "MERCHANT", GOLD_PHASE_NORMAL, true, GOLD_CTX_None},
    {"TownShipwright", S2D_Carib_Town_Shipwright_Music, "SHIPRITE", GOLD_PHASE_NORMAL, true, GOLD_CTX_None},
    // Context rows: the venue's cue while the context is on, ahead of the venue's base row.
    {"TavernBarmaid", S2D_Carib_Town_Tavern_Music, "BARMAID", GOLD_PHASE_NORMAL, false, GOLD_CTX_TavernBarmaid},
    {"MansionDaughter", S2D_Carib_Town_GovMansion_Music, "GOVDAUT", GOLD_PHASE_NORMAL, false, GOLD_CTX_MansionDaughter},
    {"MansionReward", S2D_Carib_Town_GovMansion_Music, "GOVREWRD", GOLD_PHASE_NORMAL, false, GOLD_CTX_MansionReward},
    {"MansionEnemy", S2D_Carib_Town_GovMansion_Music, "GOVENEMY", GOLD_PHASE_NORMAL, false, GOLD_CTX_MansionEnemy},
    {"PlunderDivide", S2D_Carib_DivPlunder, "DIVPLUND", GOLD_PHASE_NORMAL, false, GOLD_CTX_None},
    {"PlunderTake", S2D_Generic_Plunder, "PLUNDER", GOLD_PHASE_NORMAL, false, GOLD_CTX_None},
    // One-shot stings: the 2004 game plays each as a short .wav, Gold's is streamed (AudioSystem::AcquireSoundData).
    {"FindTreasure", S2D_Sailing_FindTreasure, "FINDTRES", GOLD_PHASE_NORMAL, false, GOLD_CTX_None},
    {"Wedding", S2D_Generic_Wedding, "WEDDING", GOLD_PHASE_NORMAL, false, GOLD_CTX_None},
    {"LostRelative", S2D_Generic_LostRelativeFM, "RELATIV1 RELATIV2 RELATIV3", GOLD_PHASE_NORMAL, true, GOLD_CTX_None},
    {"Marooned", S2D_Generic_Marooned, "JAILTUNE", GOLD_PHASE_NORMAL, false, GOLD_CTX_None},
    {"FindLostCity", S2D_Generic_FindLostCity, "BIGTREAS", GOLD_PHASE_NORMAL, false, GOLD_CTX_None},
    // The retirement screen has no cue of its own; it plays the town theme's.
    {"EndGame", S2D_Carib_Town_Main_Music, "ENDGAME", GOLD_PHASE_ENDGAME, false, GOLD_CTX_None},
};
static const int GOLD_SLOT_COUNT = (int)(sizeof(kSlots) / sizeof(kSlots[0]));

struct GoldSlotState {
    char raw[GOLD_SLOT_STRING];                 // the string as configured, written back as is
    char paths[GOLD_SLOT_TRACKS][GOLD_PATH_MAX];  // resolved files, missing ones already dropped
    int count;
    int named;   // names in raw, found or not: fewer found means a render may still bring some
    int cursor;  // the track the next play gets
    int last;    // the track the last play got (what the second resolve of the same play returns)
    int lastAdvanceMs;  // when the cursor last moved (GetElapsedTimeMs), for the restart debounce below
};
static GoldSlotState s_slots[GOLD_SLOT_COUNT];
static const char* s_lastSlotName = NULL;
// The venue cue a context change re-plays keeps the base slot's track, so the tavern after the barmaid is the tune
// it was before her, not the next one.
static int s_holdSoundId = -1;

static char s_resolved[GOLD_PATH_MAX] = "";
// Title phase: while on, the town theme's cue is Gold's TITLE. A flag rather than a timer: PrepareMusic queues the
// open a frame or more later, and the menu's own request for the cue comes seconds after the splash.
static bool s_titlePhase = false;
static bool s_endGamePhase = false;
// g_musicSound holds the menu's tune started here. That handle is outside g_audioSystem.m_music, so the game's own
// QueueStopAllMusic on leaving the menu never stops it.
static bool s_ownsMusicSound = false;

static bool GoldFileExists(const char* path) {
    FILE* file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    fclose(file);
    return true;
}

// The user game directory as fopen takes it. Off Windows the port's shell layer reports it as a drive path
// ("Z:\\Users\\...\\My Games\\game\\"), which the C library cannot open.
static void GoldUserDir(char* out, int size) {
    String documents = GetUserGameDirectory();
    const char* path = documents.m_chars;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (path[0] != '\0' && path[1] == ':') {
        path += 2;
    }
#endif
    snprintf(out, size, "%s", path);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    for (char* c = out; *c != '\0'; ++c) {
        if (*c == '\\') {
            *c = '/';
        }
    }
#endif
}

static bool GoldResolveFile(const char* file, char* out, int size) {
    if (file == NULL || file[0] == '\0') {
        return false;
    }
    if (file[0] == '/' || file[0] == '\\' || (file[1] == ':' && (file[2] == '\\' || file[2] == '/'))) {
        snprintf(out, size, "%s", file);
        return GoldFileExists(out);
    }
    snprintf(out, size, "%s/%s", s_goldMusicDir, file);
    if (GoldFileExists(out)) {
        return true;
    }
    char documents[GOLD_PATH_MAX];
    GoldUserDir(documents, GOLD_PATH_MAX);
    snprintf(out, size, "%s%s/%s", documents, s_goldMusicDir, file);
    return GoldFileExists(out);
}

// Where a tune rendered from MIDI goes (GoldMusicRender): <user game dir>/GoldMusicCache/<name>.wav.
static void GoldCachePath(const char* name, char* out, int size) {
    char documents[GOLD_PATH_MAX];
    GoldUserDir(documents, GOLD_PATH_MAX);
    snprintf(out, size, "%sGoldMusicCache/%s.wav", documents, name);
}

// <dir>/<name>.mp3, then .ogg, then .wav, in the working directory and then the user's game directory; last the
// render cache.
static bool GoldResolveSlot(const char* name, char* out, int size) {
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    static const char* const extensions[] = {".mp3", ".ogg", ".wav"};
    for (int i = 0; i < 3; ++i) {
        char file[GOLD_PATH_MAX];
        if (strchr(name, '.') != NULL) {
            snprintf(file, GOLD_PATH_MAX, "%s", name);
        } else {
            snprintf(file, GOLD_PATH_MAX, "%s%s", name, extensions[i]);
        }
        if (GoldResolveFile(file, out, size)) {
            return true;
        }
        if (strchr(name, '.') != NULL) {
            return false;
        }
    }
    GoldCachePath(name, out, size);
    return GoldFileExists(out);
}

static void GoldTraceNote(const char* text, const char* a, const char* b);

// A name whose file is missing is dropped; a slot left with no tracks leaves the cue original.
static void GoldLoadSlot(int index) {
    GoldSlotState* slot = &s_slots[index];
    slot->count = 0;
    slot->named = 0;
    slot->cursor = 0;
    slot->last = 0;
    slot->lastAdvanceMs = 0;
    char list[GOLD_SLOT_STRING];
    snprintf(list, GOLD_SLOT_STRING, "%s", slot->raw);
    char* cursor = list;
    while (*cursor != '\0' && slot->count < GOLD_SLOT_TRACKS) {
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        char* start = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') {
            ++cursor;
        }
        if (*cursor != '\0') {
            *cursor++ = '\0';
        }
        if (start[0] == '\0') {
            continue;
        }
        ++slot->named;
        if (GoldResolveSlot(start, slot->paths[slot->count], GOLD_PATH_MAX - 1)) {
            ++slot->count;
        } else {
            GoldTraceNote("slot-track-missing", kSlots[index].name, start);
        }
    }
}

void GoldMusicLoadOptions(IniFile* ini) {
    String values[GOLD_SLOT_COUNT];
    bool present[GOLD_SLOT_COUNT];
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        present[i] = false;
    }
    if (ini != NULL && ini->SetGroup("GoldMusic")) {
        int enabled = 0;
        if (ini->GetInt("GoldMusic", &enabled)) {
            g_goldMusic = enabled != 0;
        }
        String value;
        if (ini->GetString("GoldMusicDir", &value) && value.Length() > 0) {
            snprintf(s_goldMusicDir, GOLD_PATH_MAX, "%s", value.m_chars);
        }
        for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
            present[i] = ini->GetString(kSlots[i].name, &values[i]);
        }
        String gain;
        if (ini->GetString("GainDb", &gain) && gain.Length() > 0) {
            s_goldMusicGainDb = (float)atof(gain.m_chars);
        }
        int log = 0;
        if (ini->GetInt("Log", &log)) {
            g_bGoldMusicTrace = log != 0;
        }
        int capture = 0;
        if (ini->GetInt("AudioCapture", &capture)) {
            g_audioCapture = capture != 0;
        }
    }
    // An absent key takes the default; a present empty key empties the slot.
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        snprintf(s_slots[i].raw, GOLD_SLOT_STRING, "%s", present[i] ? values[i].m_chars : kSlots[i].defaults);
        GoldLoadSlot(i);
    }
    if (s_goldMusicGainDb < -40.0f) {
        s_goldMusicGainDb = -40.0f;
    } else if (s_goldMusicGainDb > 12.0f) {
        s_goldMusicGainDb = 12.0f;
    }
    // The mixer raises a voice's volume to the 10/6 power (linux/miles/src/miles.cpp); the 6/10 power here makes
    // GainDb real dB at the output.
    g_goldMusicGain = powf(10.0f, s_goldMusicGainDb / 20.0f * 0.6f);
}

void GoldMusicWriteOptions(IniFile* ini) {
    if (ini == NULL) {
        return;
    }
    ini->SetGroup("GoldMusic");
    int enabled = g_goldMusic != 0 ? 1 : 0;
    ini->PutInt("GoldMusic", &enabled);
    ini->PutString("GoldMusicDir", s_goldMusicDir);
    // Raw strings, so an edit naming a file that is missing today survives a save.
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        ini->PutString(kSlots[i].name, s_slots[i].raw);
    }
    char gainText[32];
    snprintf(gainText, sizeof(gainText), "%.1f", s_goldMusicGainDb);
    ini->PutString("GainDb", gainText);
    int log = g_bGoldMusicTrace ? 1 : 0;
    ini->PutInt("Log", &log);
    int capture = g_audioCapture != 0 ? 1 : 0;
    ini->PutInt("AudioCapture", &capture);
}

// Script ids (eScript2D) are not sound ids; the sound id is what reaches Sound2D::Open and SharedSoundData::Init.
static int GoldScriptSoundId(int script) {
    if (g_audioSystem.m_scripts2D == NULL || script < 0) {
        return -1;
    }
    return g_audioSystem.m_scripts2D[script].soundId;
}

// Contexts that are on: the tavern's, the daughter's overlay, and the mansion's Reward/Enemy (one of the two).
static int s_ctxTavern = GOLD_CTX_None;
static int s_ctxDaughter = GOLD_CTX_None;
static int s_ctxMansion = GOLD_CTX_None;
static int s_savedTavern = GOLD_CTX_None;
static int s_savedDaughter = GOLD_CTX_None;
static int s_savedMansion = GOLD_CTX_None;

static int GoldActiveContext() {
    if (s_ctxTavern != GOLD_CTX_None) {
        return s_ctxTavern;
    }
    if (s_ctxDaughter != GOLD_CTX_None) {
        return s_ctxDaughter;
    }
    return s_ctxMansion;
}

static int GoldCurrentPhase() {
    return s_titlePhase ? GOLD_PHASE_TITLE : (s_endGamePhase ? GOLD_PHASE_ENDGAME : GOLD_PHASE_NORMAL);
}

// The 2004 game has two lost-relative cues (women, men); Gold has one tune set.
static int GoldAltScript(int index) {
    return kSlots[index].script == S2D_Generic_LostRelativeFM ? S2D_Generic_LostRelativeM : -1;
}

static bool GoldSlotMatchesCue(int index, int soundId) {
    if (soundId == GoldScriptSoundId(kSlots[index].script)) {
        return true;
    }
    int alt = GoldAltScript(index);
    return alt >= 0 && soundId == GoldScriptSoundId(alt);
}

// The slot the cheat console is playing, or -1; answers ahead of phases and contexts.
static int s_debugSlot = -1;

// A slot short of tracks takes the files a render has written since it was last loaded.
static int s_renderSeen = 0;
static void GoldTakeRendered(void) {
    int finished = GoldRenderFinished();
    if (finished == s_renderSeen) {
        return;
    }
    s_renderSeen = finished;
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        if (s_slots[i].count < s_slots[i].named) {
            GoldLoadSlot(i);
        }
    }
}

// Order: debug slot, active context's row, the cue's base row. -1 is the original.
static int GoldFindSlot(int soundId) {
    GoldTakeRendered();
    if (s_debugSlot >= 0 && s_slots[s_debugSlot].count != 0 && GoldSlotMatchesCue(s_debugSlot, soundId)) {
        return s_debugSlot;
    }
    int phase = GoldCurrentPhase();
    int context = phase != GOLD_PHASE_NORMAL ? GOLD_CTX_None : GoldActiveContext();
    if (context != GOLD_CTX_None) {
        for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
            if (kSlots[i].context == context && s_slots[i].count != 0 && GoldSlotMatchesCue(i, soundId)) {
                return i;
            }
        }
    }
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        if (kSlots[i].context == GOLD_CTX_None && s_slots[i].count != 0 && kSlots[i].phase == phase &&
            GoldSlotMatchesCue(i, soundId)) {
            return i;
        }
    }
    return -1;
}

bool GoldMusicClaimsCue(int soundId) {
    if (g_goldMusic == 0) {
        return false;
    }
    return GoldFindSlot(soundId) >= 0;
}

// The cursor moves once per play: advance is true for Sound2D::Open and false for the SharedSoundData::Init call of
// the same play, which must see the track Open chose.
const char* GoldMusicResolveFilename(int soundId, const char* vanillaName, bool advance) {
    s_lastSlotName = NULL;
    if (g_goldMusic == 0) {
        return vanillaName;
    }
    int found = GoldFindSlot(soundId);
    if (found >= 0) {
        const GoldSlotDef* def = &kSlots[found];
        GoldSlotState* slot = &s_slots[found];
        int pick = slot->last;
        // Arriving in town starts the street cue twice ~130 ms apart (script 95's PlayMusicIfIdle, then the town's
        // own script 7), which skipped every other track: a restart within a second keeps its track.
        int nowMs = (int)GetElapsedTimeMs();
        if (advance && soundId == s_holdSoundId) {
            s_holdSoundId = -1;
            advance = false;
        }
        if (advance && slot->lastAdvanceMs != 0 && nowMs - slot->lastAdvanceMs < GOLD_RESTART_DEBOUNCE_MS &&
            nowMs >= slot->lastAdvanceMs) {
            advance = false;
        }
        if (advance) {
            pick = def->cycles ? slot->cursor : 0;
            slot->last = pick;
            slot->cursor = def->cycles ? (pick + 1) % slot->count : 0;
            slot->lastAdvanceMs = nowMs != 0 ? nowMs : 1;
        }
        snprintf(s_resolved, GOLD_PATH_MAX, "%s", slot->paths[pick]);
        s_lastSlotName = def->name;
        return s_resolved;
    }
    return vanillaName;
}

static void GoldSetPhase(bool on, const char* reason) {
    bool changed = s_titlePhase != on;
    s_titlePhase = on;
    GoldMusicLog("title-phase", "state=%s reason=%s changed=%d", on ? "on" : "off", reason, changed ? 1 : 0);
}

static void GoldSetOwns(bool on, const char* reason) {
    bool changed = s_ownsMusicSound != on;
    s_ownsMusicSound = on;
    GoldMusicLog("title-owner", "state=%s reason=%s changed=%d", on ? "on" : "off", reason, changed ? 1 : 0);
}
#define GOLD_PHASE(on, reason) GoldSetPhase(on, reason)
#define GOLD_OWNS(on, reason) GoldSetOwns(on, reason)

// A tune with no audio file but a MIDI source (<name>.mid, or the DOS game's RSOUND.PIR / ASOUND.PIR in the Gold
// folder) is rendered once into the cache. The title is rendered first and at once, so the menu can play it.
static bool GoldResolveAny(const char* const* names, int count, char* out, int size) {
    for (int i = 0; i < count; ++i) {
        if (GoldResolveFile(names[i], out, size)) {
            return true;
        }
    }
    return false;
}

static void GoldMusicRenderMissing(void) {
    if (g_goldMusic == 0 || GoldRenderBusy()) {
        return;
    }
    static const char* const drivers[] = {"RSOUND.PIR", "rsound.pir", "ASOUND.PIR", "asound.pir"};
    char driver[GOLD_PATH_MAX];
    bool haveDriver = GoldResolveAny(drivers, 4, driver, GOLD_PATH_MAX);
    static GoldRenderJob jobs[GOLD_SLOT_COUNT * GOLD_SLOT_TRACKS];
    int count = 0;
    bool titleFirst = false;
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        char list[GOLD_SLOT_STRING];
        snprintf(list, GOLD_SLOT_STRING, "%s", s_slots[i].raw);
        for (char* name = strtok(list, " \t"); name != NULL; name = strtok(NULL, " \t")) {
            bool seen = strchr(name, '.') != NULL || strlen(name) >= sizeof(jobs[0].name);
            for (int j = 0; j < count && !seen; ++j) {
                seen = strcmp(jobs[j].name, name) == 0;
            }
            char found[GOLD_PATH_MAX];
            if (seen || GoldResolveSlot(name, found, GOLD_PATH_MAX)) {
                continue;
            }
            GoldRenderJob* job = &jobs[count];
            char midi[2][64];
            snprintf(midi[0], sizeof(midi[0]), "%s.mid", name);
            snprintf(midi[1], sizeof(midi[1]), "%s.MID", name);
            const char* const midiNames[] = {midi[0], midi[1]};
            if (!GoldResolveAny(midiNames, 2, job->midi, GOLD_RENDER_PATH)) {
                if (!haveDriver) {
                    continue;
                }
                job->midi[0] = '\0';
            }
            snprintf(job->name, sizeof(job->name), "%s", name);
            GoldCachePath(name, job->wav, GOLD_RENDER_PATH);
            if (count == 0 && i == 0) {
                titleFirst = true;
            }
            ++count;
        }
    }
    if (count == 0) {
        return;
    }
    char bank[GOLD_PATH_MAX];
    if (!GoldResolveFile("gm_subset.sf2", bank, GOLD_PATH_MAX)) {
        snprintf(bank, GOLD_PATH_MAX, "pirates64_assets/gm_subset.sf2");
    }
    char documents[GOLD_PATH_MAX];
    GoldUserDir(documents, GOLD_PATH_MAX);
    char cache[GOLD_PATH_MAX];
    snprintf(cache, GOLD_PATH_MAX, "%sGoldMusicCache", documents);
    GoldMusicLog("render-start", "tracks=%d title=%d driver=%s bank=%s", count, titleFirst ? 1 : 0,
                 haveDriver ? driver : "-", bank);
    if (GoldRenderStart(jobs, count, titleFirst, bank, haveDriver ? driver : NULL, cache)) {
        GoldTakeRendered();
    }
}

void GoldMusicStartTitleMusic(void) {
    GoldMusicRenderMissing();
    if (g_goldMusic == 0 || s_slots[0].count == 0) {
        return;
    }
    GOLD_PHASE(true, "GoldMusicStartTitleMusic");
    GOLD_OWNS(true, "GoldMusicStartTitleMusic");
    PrepareMusic(S2D_Carib_Town_Main_Music, -1, 0, -1);
    StartPreparedMusic();
    GoldMusicTrace("title");
}

static Sound2D* s_titleSound = NULL;

void GoldMusicNoteOpened(Sound2D* sound) {
    if (s_lastSlotName == kSlots[0].name) {
        s_titleSound = sound;
    }
}

void GoldMusicNoteReleased(Sound2D* sound) {
    if (sound == s_titleSound) {
        s_titleSound = NULL;
    }
}

void GoldMusicEndTitlePhase(void) {
    GOLD_PHASE(false, "GoldMusicEndTitlePhase");
    // Same 1 s fade as the menu's ambience (StopIntroTavernSounds).
    if (s_titleSound != NULL) {
        GoldMusicTrace("title-stop");
        if (s_titleSound == g_musicSound) {
            QueueStopSound2D(&g_musicSound, -1, 1.0f);
            g_bMusicPlaying = false;
        } else {
            QueueStopSound2D(&s_titleSound, -1, 1.0f);
        }
    }
    if (s_ownsMusicSound) {
        GOLD_OWNS(false, "GoldMusicEndTitlePhase");
    }
}

bool GoldMusicTitleIsActive(void) {
    return g_goldMusic != 0 && s_titlePhase && s_slots[0].count != 0;
}

void GoldMusicSetEndGame(bool on) {
    if (s_endGamePhase == on) {
        return;
    }
    s_endGamePhase = on;
    GoldMusicLog("endgame-phase", "state=%s", on ? "on" : "off");
}

void GoldMusicApplyLive(void) {
    GOLD_PHASE(false, "GoldMusicApplyLive");
    GOLD_OWNS(false, "GoldMusicApplyLive");
    if (g_musicSound != NULL) {
        ReleaseSound2D(&g_musicSound);
    }
    if (g_goldMusic != 0) {
        GoldMusicStartTitleMusic();
        return;
    }
    // Back to the original menu theme (the cue StartIntroTavernSounds picks).
    GOLD_OWNS(true, "GoldMusicApplyLive");
    PrepareMusic(S2D_Carib_Town_Main_Music, -1, 0, -1);
    StartPreparedMusic();
}

static int GoldContextScript(int context) {
    if (context == GOLD_CTX_None) {
        return -1;
    }
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        if (kSlots[i].context == context) {
            return kSlots[i].script;
        }
    }
    return -1;
}

static bool GoldContextHasTune(int context) {
    if (context == GOLD_CTX_None) {
        return false;
    }
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        if (kSlots[i].context == context) {
            return s_slots[i].count != 0;
        }
    }
    return false;
}

static const char* GoldContextName(int context) {
    if (context == GOLD_CTX_None) {
        return "None";
    }
    for (int i = 0; i < GOLD_SLOT_COUNT; ++i) {
        if (kSlots[i].context == context) {
            return kSlots[i].name;
        }
    }
    return "None";
}

static void GoldContextLog(const char* what, int context, int before, int after) {
    GoldMusicLog("context", "%s ctx=%s active %s -> %s", what, GoldContextName(context), GoldContextName(before),
                 GoldContextName(after));
}
#define GOLD_CTX_LOG(what, context, before, after) GoldContextLog(what, context, before, after)

void GoldMusicHoldNext(int script) {
    if (script >= 0 && g_goldMusic != 0) {
        s_holdSoundId = GoldScriptSoundId(script);
        GoldMusicLog("hold", "script=%d sound=%d", script, s_holdSoundId);
    }
}

static void GoldReplayVenue(int script) {
    if (script < 0) {
        return;
    }
    s_holdSoundId = GoldScriptSoundId(script);
    QueueStopAllMusic(0.0f);
    QueuePlayMusic(script, true, 0.0f, true, -1, -1, -1, NULL, g_townMusicVariant);
}

static int* GoldContextVar(int context) {
    switch (context) {
        case GOLD_CTX_TavernBarmaid:
            return &s_ctxTavern;
        case GOLD_CTX_MansionDaughter:
            return &s_ctxDaughter;
        case GOLD_CTX_MansionReward:
        case GOLD_CTX_MansionEnemy:
            return &s_ctxMansion;
    }
    return NULL;
}

void GoldMusicSetContext(int context) {
    int* var = GoldContextVar(context);
    if (g_goldMusic == 0 || var == NULL || !GoldContextHasTune(context) || *var == context) {
        return;
    }
    int before = GoldActiveContext();
    *var = context;  // Reward and Enemy share one variable: the last set wins
    int after = GoldActiveContext();
    GOLD_CTX_LOG("set", context, before, after);
    if (after != before) {
        GoldReplayVenue(GoldContextScript(after));
    }
}

void GoldMusicEndContext(int context, bool replayBase) {
    int* var = GoldContextVar(context);
    if (g_goldMusic == 0 || var == NULL || *var != context) {
        return;
    }
    int before = GoldActiveContext();
    *var = GOLD_CTX_None;
    int after = GoldActiveContext();
    GOLD_CTX_LOG("end", context, before, after);
    if (replayBase && after != before) {
        GoldReplayVenue(GoldContextScript(context));
    }
}

void GoldMusicClearContexts(void) {
    s_savedTavern = s_ctxTavern;
    s_savedDaughter = s_ctxDaughter;
    s_savedMansion = s_ctxMansion;
    if (s_ctxTavern != GOLD_CTX_None || s_ctxDaughter != GOLD_CTX_None || s_ctxMansion != GOLD_CTX_None) {
        GOLD_CTX_LOG("clear", GOLD_CTX_None, GoldActiveContext(), GOLD_CTX_None);
    }
    s_ctxTavern = s_ctxDaughter = s_ctxMansion = GOLD_CTX_None;
}

void GoldMusicRestoreContexts(void) {
    int tavern = s_savedTavern;
    int daughter = s_savedDaughter;
    int mansion = s_savedMansion;
    s_savedTavern = s_savedDaughter = s_savedMansion = GOLD_CTX_None;
    if (g_goldMusic == 0 || GoldActiveContext() != GOLD_CTX_None) {
        return;
    }
    // Not through GoldMusicSetContext: the cue is replayed once, for the winning context.
    if (GoldContextHasTune(tavern)) {
        s_ctxTavern = tavern;
    }
    if (GoldContextHasTune(daughter)) {
        s_ctxDaughter = daughter;
    }
    if (GoldContextHasTune(mansion)) {
        s_ctxMansion = mansion;
    }
    int active = GoldActiveContext();
    GOLD_CTX_LOG("restore", active, GOLD_CTX_None, active);
    if (active != GOLD_CTX_None) {
        GoldReplayVenue(GoldContextScript(active));
    }
}

static bool GoldTitleArmed(void) {
    return s_titlePhase;
}

// The game thread (PrepareMusic ...) and the audio thread (queue commands, the snapshot) both write the trace, so
// every line goes through GoldTraceWrite under one lock. The file stays open for the run: opened on the first line,
// flushed after each (a crash keeps the tail), closed at exit.
struct GoldTraceLock {
    CRITICAL_SECTION section;
    FILE* file;
    bool tried;
    GoldTraceLock() : file(NULL), tried(false) {
        InitializeCriticalSection(&section);
    }
};

static GoldTraceLock& GoldLock() {
    static GoldTraceLock lock;
    return lock;
}

static void GoldTraceClose(void) {
    GoldTraceLock& lock = GoldLock();
    EnterCriticalSection(&lock.section);
    if (lock.file != NULL) {
        fclose(lock.file);
        lock.file = NULL;
    }
    lock.tried = true;  // nothing reopens it during shutdown
    LeaveCriticalSection(&lock.section);
}

// music-trace.log is in the game's user folder, the one Config.ini is loaded from.
static void GoldTraceWrite(const char* line) {
    GoldTraceLock& lock = GoldLock();
    EnterCriticalSection(&lock.section);
    if (!lock.tried) {
        lock.tried = true;
        String directory = GetUserGameDirectory();
        char path[GOLD_PATH_MAX];
        snprintf(path, GOLD_PATH_MAX, "%smusic-trace.log", directory.m_chars);
        lock.file = fopen(path, "a");
        if (lock.file != NULL) {
            atexit(GoldTraceClose);
        }
    }
    if (lock.file != NULL) {
        fprintf(lock.file, "%s\n", line);
        fflush(lock.file);
    }
    LeaveCriticalSection(&lock.section);
}

static const int GOLD_LOG_MAX = 2048;

// A load-time note (a slot track whose file is missing). Written only when [GoldMusic] Log is on.
static void GoldTraceNote(const char* text, const char* a, const char* b) {
    if (!g_bGoldMusicTrace) {
        return;
    }
    char line[GOLD_LOG_MAX];
    snprintf(line, sizeof(line), "label=%s slot=%s track=%s", text, a, b);
    GoldTraceWrite(line);
}

// The cues the town's music plays (Gold's table is built on these); the trace lists them whatever else it skips.
static bool GoldIsMusicCue(int soundId) {
    static const int kMusicScripts[] = {S2D_Carib_Town_Main_Music, S2D_Carib_Town_Tavern_Music,
                                        S2D_Carib_Town_GovMansion_Music, S2D_Carib_Town_Merchant_Music,
                                        S2D_Carib_Town_Shipwright_Music, S2D_Town_Sneak_Level1_Music,
                                        S2D_Town_Sneak_Level2_Music, S2D_Town_Sneak_Level3_Music};
    for (int i = 0; i < (int)(sizeof(kMusicScripts) / sizeof(kMusicScripts[0])); i++) {
        if (soundId == GoldScriptSoundId(kMusicScripts[i])) {
            return true;
        }
    }
    return false;
}

// Called before Sound2D::Open copies the answer over its own buffer, so vanilla and chosen are both readable. Only
// music cues and cues Gold rewrote are written; a full run would otherwise log every footstep.
void GoldMusicTraceOpen(int soundId, const char* vanillaName, const char* chosen) {
    if (!g_bGoldMusicTrace || vanillaName == NULL || chosen == NULL) {
        return;
    }
    bool rewritten = strcmp(vanillaName, chosen) != 0;
    if (!rewritten && !GoldIsMusicCue(soundId)) {
        return;
    }
    char line[GOLD_LOG_MAX];
    int length = snprintf(line, sizeof(line), "label=open elapsed=%d cue=%d vanilla=%s chosen=%s gold=%d armed=%d",
                          (int)GetElapsedTimeMs(), soundId, vanillaName, chosen, g_goldMusic,
                          GoldTitleArmed() ? 1 : 0);
    if (rewritten && s_lastSlotName != NULL && length > 0 && length < (int)sizeof(line)) {
        snprintf(line + length, sizeof(line) - length, " slot=%s", s_lastSlotName);
    }
    GoldTraceWrite(line);
}

// Not gated by Log: the debug key (Ctrl+M) writes it on demand.
void GoldMusicTrace(const char* label) {
    int cue = -1;
    int position = -1;
    int looping = 0;
    if (g_musicSound != NULL) {
        cue = g_musicSound->GetSoundId();
        position = g_musicSound->GetPosition();
        looping = g_musicSound->IsLooping() ? 1 : 0;
    }
    char line[GOLD_LOG_MAX];
    snprintf(line, sizeof(line),
             "label=%s elapsed=%d musicSound=%d cue=%d pos=%dms loop=%d gold=%d armed=%d dir=%s title=%s",
             label != NULL ? label : "-", (int)GetElapsedTimeMs(), g_musicSound != NULL ? 1 : 0, cue, position, looping,
             g_goldMusic, GoldTitleArmed() ? 1 : 0, s_goldMusicDir, s_slots[0].count != 0 ? s_slots[0].paths[0] : "-");
    GoldTraceWrite(line);
}

void GoldMusicTraceStream(const char* label, const char* path, int size) {
    if (!g_bGoldMusicTrace) {
        return;
    }
    char line[GOLD_LOG_MAX];
    snprintf(line, sizeof(line), "label=%s elapsed=%d file=%s size=%d gold=%d armed=%d", label != NULL ? label : "-",
             (int)GetElapsedTimeMs(), path != NULL ? path : "-", size, g_goldMusic, GoldTitleArmed() ? 1 : 0);
    GoldTraceWrite(line);
}

void GoldMusicLog(const char* label, const char* fmt, ...) {
    if (!g_bGoldMusicTrace) {
        return;
    }
    char text[GOLD_LOG_MAX];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt != NULL ? fmt : "", args);
    va_end(args);
    char line[GOLD_LOG_MAX + 128];
    snprintf(line, sizeof(line), "label=%s elapsed=%d %s", label != NULL ? label : "-", (int)GetElapsedTimeMs(), text);
    GoldTraceWrite(line);
}

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
// The mixer thread's clock for audio-levels.log's elapsed=. GetElapsedTimeMs is safe there: its function-local static
// is initialised on the game thread's first call (GoldMusicAudioCaptureStart), before the mixer starts.
static int GoldCaptureClock(void) {
    return (int)GetElapsedTimeMs();
}
#endif

void GoldMusicAudioCaptureStart(void) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (g_audioCapture == 0) {
        return;
    }
    GetElapsedTimeMs();  // first call on the game thread
    MilesDebugSetCaptureClock(GoldCaptureClock);
    String directory = GetUserGameDirectory();
    if (!MilesDebugStartCapture(directory.m_chars)) {
        fprintf(stderr, "pirates64: audio capture did not start (%saudio-capture.wav)\n", directory.m_chars);
    }
#endif
}

void GoldMusicLogPlay(const char* via, int script, float volume, int variant, bool loop, float fadeTime) {
    if (!g_bGoldMusicTrace) {
        return;
    }
    GoldMusicLog("music-play", "via=%s script=%d sound=%d variant=%d loop=%d fade=%.2f vol=%.2f", via, script,
                 GoldScriptSoundId(script), variant, loop ? 1 : 0, fadeTime, volume);
}

const char* GoldMusicHandleName(const void* handle) {
    if (handle == NULL) {
        return NULL;
    }
    if (handle == (const void*)&g_musicSound) {
        return "music";
    }
    if (handle == (const void*)&g_music2Sound) {
        return "music2";
    }
    if (handle == (const void*)&g_menuMusicSound) {
        return "menu";
    }
    return NULL;
}

static bool GoldIsMusicChannel(const Script2D* script) {
    // Type 1 is VC_Music. By number: the type-name table is not safe to read from the audio thread.
    return script != NULL && script->soundType == 1;
}

// Once the buffer is full the rest is dropped (truncated=1 tells the reader).
static void GoldAppend(char* buffer, int size, int* length, bool* truncated, const char* fmt, ...) {
    if (*truncated) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    int wrote = vsnprintf(buffer + *length, (size_t)(size - *length), fmt, args);
    va_end(args);
    if (wrote < 0 || *length + wrote >= size) {
        *truncated = true;
        *length = size - 1;
        return;
    }
    *length += wrote;
}

void GoldMusicSnapshot(void) {
    if (!g_bGoldMusicTrace) {
        return;
    }
    static int s_lastMs = -100000;
    int now = (int)GetElapsedTimeMs();
    if (now - s_lastMs < 500 && now >= s_lastMs) {
        return;
    }
    s_lastMs = now;

    char line[GOLD_LOG_MAX - 64];
    int length = 0;
    bool truncated = false;
    int live = 0;
    // Entries are built first so the line can start with live=N.
    char entries[GOLD_LOG_MAX - 256];
    int entriesLength = 0;
    bool entriesTruncated = false;
    entries[0] = '\0';
    for (size_t i = 0; i < g_audioSystem.m_sounds2D.size(); i++) {
        Sound2D* sound = g_audioSystem.m_sounds2D[i];
        if (sound == NULL || !sound->IsInitialised()) {
            continue;
        }
        bool streamed = sound->IsStreamed();
        int soundId = sound->GetSoundId();
        bool music = GoldIsMusicChannel(sound->GetScript2D()) || (soundId >= 0 && GoldIsMusicCue(soundId));
        if (sound == g_musicSound || sound == g_music2Sound || sound == g_menuMusicSound) {
            music = true;
        }
        if (!streamed && !music) {
            continue;
        }
        live++;
        float volume = 0.0f;
        sound->GetVolume(&volume);
        int position = streamed ? sound->GetPosition() : -1;
        GoldAppend(entries, (int)sizeof(entries), &entriesLength, &entriesTruncated,
                   " {%p id=%d file=%s pos=%dms vol=%.2f mix=%.3f ch=%d play=%d loop=%d}%s%s%s", (void*)sound, soundId,
                   sound->m_traceName[0] != '\0' ? sound->m_traceName : "-", position, volume,
                   sound->GetTraceMixVolume(), sound->GetTraceChannel(),
                   sound->IsPlaying() ? 1 : 0, sound->IsLooping() ? 1 : 0, sound == g_musicSound ? "[music]" : "",
                   sound == g_music2Sound ? "[music2]" : "", sound == g_menuMusicSound ? "[menu]" : "");
    }
    GoldAppend(line, (int)sizeof(line), &length, &truncated, "live=%d phase=%d owns=%d handles=%p/%p/%p", live,
               s_titlePhase ? 1 : 0, s_ownsMusicSound ? 1 : 0, (void*)g_musicSound, (void*)g_music2Sound,
               (void*)g_menuMusicSound);
    if (live != 0) {
        GoldAppend(line, (int)sizeof(line), &length, &truncated, "%s", entries);
    }
    if (truncated || entriesTruncated) {
        GoldAppend(line, (int)sizeof(line), &length, &truncated, " ...");
        line[sizeof(line) - 1] = '\0';
        GoldMusicLog("now", "%s truncated=1", line);
        return;
    }
    GoldMusicLog("now", "%s", line);
}

int GoldMusicSlotCount(void) {
    return GOLD_SLOT_COUNT;
}

const char* GoldMusicSlotName(int index, int* tracks, const char** firstTrack) {
    if (index < 0 || index >= GOLD_SLOT_COUNT) {
        return NULL;
    }
    if (tracks != NULL) {
        *tracks = s_slots[index].count;
    }
    if (firstTrack != NULL) {
        *firstTrack = s_slots[index].count != 0 ? s_slots[index].paths[0] : "-";
    }
    return kSlots[index].name;
}

bool GoldMusicDebugPlay(const char* name, char* error, int errorSize) {
    int found = -1;
    for (int i = 0; i < GOLD_SLOT_COUNT && name != NULL; ++i) {
        if (_stricmp(kSlots[i].name, name) == 0) {
            found = i;
        }
    }
    const char* problem = NULL;
    if (g_goldMusic == 0) {
        problem = "Gold music is off";
    } else if (found < 0) {
        problem = "no such slot (goldmusic list)";
    } else if (s_slots[found].count == 0) {
        problem = "the slot has no tracks";
    }
    if (problem != NULL) {
        if (error != NULL) {
            snprintf(error, errorSize, "%s", problem);
        }
        return false;
    }
    // The override is on until the cue has started: the open runs on the audio thread, after PrepareMusic returns.
    QueueStopAllMusic(0.0f);
    if (g_musicSound != NULL) {
        ReleaseSound2D(&g_musicSound);
    }
    s_debugSlot = found;
    GoldMusicLog("debug-play", "slot=%s script=%d", kSlots[found].name, kSlots[found].script);
    PrepareMusic(kSlots[found].script, -1, -1, -1);
    StartPreparedMusic();
    s_debugSlot = -1;
    return true;
}

const char* GetGoldMusicName(int value) {
    return value != 0 ? "Gold (1993)" : "Original (2004)";
}

int NextGoldMusic(int value) {
    return value != 0 ? 0 : 1;
}

#endif  // PIRATES_MODERN
