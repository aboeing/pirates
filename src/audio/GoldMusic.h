#ifndef AUDIO_GOLDMUSIC_H
#define AUDIO_GOLDMUSIC_H

// Gold Music: Sid Meier's Pirates! Gold's recordings, played from an outside directory of mp3s in place of the 2004
// music cues. Config.ini [GoldMusic]: GoldMusic (switch), GoldMusicDir, and one key per slot (a list of track
// names; a missing key takes its default, an empty one leaves the cue original). Off is the original game.
//
// The redirect sits where a cue's sound file is named (Sound2D::Open, SharedSoundData::Init); the loads around it
// are unaware of Gold. The mp3s go through the Miles build's own decoder and the streamed path.
extern int g_goldMusic;        // 0 the 2004 soundtrack, 1 Gold's
extern bool g_bGoldMusicTrace;  // [GoldMusic] Log: whether music-trace.log is written
extern int g_audioCapture;     // [GoldMusic] AudioCapture, default 0: audio-capture.wav and audio-levels.log next to it
extern float g_goldMusicGain;  // [GoldMusic] GainDb as the voice-volume factor Sound2D::GetMixVolume applies

class IniFile;

// [GoldMusic] group: Dir and the slot table. Called with the config file loaded, from LoadModernOptions.
void GoldMusicLoadOptions(IniFile* ini);
// Written back with the rest of the config.
void GoldMusicWriteOptions(IniFile* ini);

// The file a cue is loaded from: Gold's when the switch is on and the cue's slot has a file, otherwise vanillaName
// itself (the same pointer). Valid until the next call.
//
// A slot holds up to 8 tracks played round robin (Title never cycles). advance true starts a play and moves the slot
// to its next track; false returns the track the last advancing call chose. Sound2D::Open passes true,
// SharedSoundData::Init (the same play, asked again) false.
const char* GoldMusicResolveFilename(int soundId, const char* vanillaName, bool advance);

// Gold's title theme on the music channel, from the loading screen's splash rather than the menu scene. No-op when
// Gold is off or Title is empty.
void GoldMusicStartTitleMusic(void);
// The menu scene is being left: the town theme's cue is the original's again.
void GoldMusicEndTitlePhase(void);
class Sound2D;
// Sound2D::Open / release: Gold Music keeps its own handle on the title's stream, because the new-career intro's
// prepared tunes repoint g_musicSound (ForgetSound2D) without stopping what it held.
void GoldMusicNoteOpened(Sound2D* sound);
void GoldMusicNoteReleased(Sound2D* sound);
// Gold's title owns the music channel: the menu scene keeps it playing instead of restarting the cue.
bool GoldMusicTitleIsActive(void);
// Whether a play of soundId now would be answered with a Gold file (no cursor moves). MusicPlayer::Play cuts
// instead of cross-fading for these: carried positions start unrelated recordings part-way in.
bool GoldMusicClaimsCue(int soundId);
// The retirement screen is up: until it is off, the town theme's cue is Gold's ENDGAME. Off around the screen's own
// mansion replays so they keep the town tunes.
void GoldMusicSetEndGame(bool on);
// The switch changed while the menu is up: re-arms the music channel so the choice is heard now.
void GoldMusicApplyLive(void);

// One line to music-trace.log: what is playing, how far in, and how Gold is set up. Ctrl+M calls it; not gated by Log.
void GoldMusicTrace(const char* label);
// Sound2D::Open calls this for every cue it names; logs music cues and anything Gold rewrote when Log is on.
void GoldMusicTraceOpen(int soundId, const char* vanillaName, const char* chosen);

// One line per streamed Gold file SharedSoundData::Init opens (or fails to), when Log is on.
void GoldMusicTraceStream(const char* label, const char* path, int size);

#if defined(PIRATES_MODERN)
// Trace line `label=<label> elapsed=<ms> <text>` (when [GoldMusic] Log is on). Safe from any thread.
void GoldMusicLog(const char* label, const char* fmt, ...);
// Starts the audio capture (linux/miles capture.h) when [GoldMusic] AudioCapture is on, next to music-trace.log and
// on the same elapsed= clock. Call after the audio driver is open. No-op on the Windows builds.
void GoldMusicAudioCaptureStart(void);
// A music request as the audio system gets it; via names the entry point.
void GoldMusicLogPlay(const char* via, int script, float volume, int variant, bool loop, float fadeTime);
// "music", "music2" or "menu" when handle is the address of that global (&g_musicSound ...), else NULL.
const char* GoldMusicHandleName(const void* handle);
// Every 500 ms, one label=now line of the live streams and music sounds. Audio thread.
void GoldMusicSnapshot(void);
#endif

// Context tunes: a venue's own theme (Tavern, GovMansion) is swapped for a context's tune while the context is on,
// and the base theme restarts from the top when it ends. No-ops when Gold is off or the context's slot is empty.
// TavernBarmaid: the barmaid's talk. MansionDaughter: the governor's daughter speaking. MansionReward: the governor
// granted something. MansionEnemy: a hostile governor, or an offer refused. Reward and Enemy stay until the
// mansion is left and replace each other (the last set wins). MansionDaughter overlays them: a later Reward/Enemy
// is remembered without interrupting her, and when she is done the venue cue is replayed and answers with it.
enum eGoldContext {
    GOLD_CTX_None = 0,
    GOLD_CTX_TavernBarmaid,
    GOLD_CTX_MansionDaughter,
    GOLD_CTX_MansionReward,
    GOLD_CTX_MansionEnemy,
};
// Turns a context on and replays its venue cue (hard cut). No-op if already on.
void GoldMusicSetContext(int context);
// Turns a context off (only if it is on); with replayBase the venue cue is replayed so the next tune starts now.
void GoldMusicEndContext(int context, bool replayBase);
// Forgets every context without touching the music, as a venue is left. Remembered for GoldMusicRestoreContexts.
void GoldMusicClearContexts(void);
// For a venue left and re-entered mid-scene (a duel, a dance): turns back on what GoldMusicClearContexts cleared and
// replays the cue. Call right after the venue's sounds restart.
void GoldMusicRestoreContexts(void);
// The next play of this script's slot keeps its track (the tavern after a duel).
void GoldMusicHoldNext(int script);

#if defined(PIRATES_MODERN)
// Cheat console (goldmusic): the slot table, and a slot played on the music channel now.
int GoldMusicSlotCount(void);
const char* GoldMusicSlotName(int index, int* tracks, const char** firstTrack);
// Plays the slot named name (case-insensitive), hard-cut. False, with error filled when not NULL, if it is unknown,
// empty, or Gold is off.
bool GoldMusicDebugPlay(const char* name, char* error, int errorSize);
#endif

const char* GetGoldMusicName(int value);
int NextGoldMusic(int value);

#endif
