#ifndef AUDIO_SOUND_H
#define AUDIO_SOUND_H

#include <NiAVObject.h>
#include <NiPoint3.h>

#include "audio/AudioDefines.h"
#include "game/GameTypes.h"

struct Script2D;
struct Script3D;

class Sound;
class SharedSoundData;

// The root of the sound classes: five pure slots and the destructor.
class SoundObject {
public:
    // Shuts the sound down and gives it back to its pool.
    virtual void Destroy() = 0;
    // SetParams has been called.
    virtual bool HasParams() = 0;
    // Starts the sound from the parameters SetParams gave it; name is a file's name for a sound played from memory,
    // else NULL.
    virtual bool Init(const char* name) = 0;
    // Stops it in the driver, releases its sound data, takes it out of the audio system's list.
    virtual bool Shutdown() = 0;
    virtual bool IsInitialised() = 0;
    virtual ~SoundObject() {}
};

// A volume fade of a sound (Sound::UpdateFade), inside its parameters.
struct SoundFade {
    enum {
        SFS_None = 0,
        SFS_InDone = 1,
        SFS_OutDone = 2,  // the sound is stopped
        SFS_In = 3,
        SFS_Out = 4,
    };

    SoundFade() : state(SFS_None), duration(0.0f), start(0.0f), current(0.0f), from(0.0f), to(0.0f), paused(0.0f),
                  sound(NULL) {}

    // The volume at time; -1 when not fading.
    float Update(float time);

    int state;
    float duration;
    float start;    // the audio system's time
    float current;
    float from;
    float to;
    float paused;   // seconds spent paused since the start
    Sound* sound;
};

// A playing sound, as the game holds it: callers keep a Sound* in a handle of their own (a Sound** goes into the
// audio commands, and SoundFade holds one). Sound2D and Sound3D share slots 6..46: the slot functions agree in what
// they do, and SoundFade::Update calls slots 7, 8, 9 and 17 on either kind; the compiler drops this class's vtable
// (NOTES 2026-11-13, u131). From slot 47 on the two differ.
class Sound : public SoundObject {
public:
    // Reports the play position (with reportStart), restarts a looping script after its delay, applies the volume.
    virtual void Update(float elapsed) = 0;
    // Resumes a paused sound, else starts it (Init first when it is not initialised).
    virtual bool Play() = 0;
    virtual bool Pause() = 0;
    // Streamed sounds only (AIL_service_stream); false for a sample.
    virtual bool ServiceStream() = 0;
    // From the start, in the driver (AIL_start_sample / AIL_start_stream).
    virtual bool Restart() = 0;
    // Stops it in the driver while it plays or is paused (AIL_stop_sample / AIL_pause_stream).
    virtual bool Halt() = 0;
    virtual int GetFadeState() = 0;  // SoundFade::state
    // The fade's volume at time (SoundFade::Update).
    virtual float UpdateFade(float time) = 0;
    // Fades out from level (-1: the volume) to 0, or in from 0 to level, over time seconds from start (the audio
    // system's time; -1: now); paused is subtracted from the time elapsed (SoundFade::paused).
    virtual bool FadeOut(float time, float start, float paused, float level) = 0;
    virtual bool FadeIn(float time, float start, float paused, float level) = 0;
    virtual bool IsPlaying() = 0;
    virtual bool IsPaused() = 0;
    virtual bool IsLooping() = 0;
    // Plays count times (loop clear: once; count 0: once; -1: forever).
    virtual bool SetLoop(bool loop, int count) = 0;
    // Bytes of the variant it plays; 0 without sound data.
    virtual DWORD GetDataSize() = 0;
    // The driver's end callback: the sample or stream has played out.
    virtual void OnEnd() = 0;
    // True once the sound has played out; AudioSystem's update destroys it then.
    virtual bool IsFinished() = 0;
    // finished: mark it finished (AudioSystem destroys it); a streamed sound's data is released then.
    virtual void Stop(bool finished) = 0;
    // 0..1 (clamped); fix sets SPF_Volume so that the script's random volume no longer replaces it.
    virtual bool SetVolume(float volume, bool fix) = 0;
    virtual bool GetVolume(float* volume) = 0;
    // Hz added to the playback rate the sound data has.
    virtual bool SetPitch(int pitch) = 0;
    virtual bool GetPitch(int* pitch) = 0;
    virtual bool GetBaseRate(int* rate) = 0;
    virtual float GetVolumeScale() = 0;
    // A factor on the volume (the sound group's level); 1 by default. Applied at the next update.
    virtual void SetVolumeScale(float scale) = 0;
    virtual int GetSoundId() = 0;
    // Played from a Miles stream, not from a sample loaded whole.
    virtual bool IsStreamed() = 0;
    // The driver's play position (milliseconds for a stream).
    virtual int GetPosition() = 0;
    virtual bool SetPosition(int position) = 0;
    // The params' volumeFlag, handed with the volume to the driver (which ignores it).
    virtual bool GetVolumeFlag() = 0;
    virtual void SetVolumeFlag(bool value) = 0;
    // eSoundParamFlags.
    virtual bool HasFlags(int flags) = 0;
    virtual void AddFlags(int flags) = 0;
    virtual void RemoveFlags(int flags) = 0;
    // Shutdown, then the state of a sound fresh from the pool.
    virtual void Clear() = 0;
    // What Init does once the audio system is up and the sound is not initialised yet: makes room for a voice,
    // acquires the sound data, opens the sample (or takes the stream) and applies the script.
    virtual bool Open(const char* name) = 0;
    // 0 while it plays, else the audio system's time it last started: the voice stealers stop the lowest first.
    virtual float GetPriority() = 0;
    // A Sound2DParams for a Sound2D, a Sound3DParams for a Sound3D.
    virtual bool SetParams(const void* params) = 0;
    virtual bool GetParams(void* params) = 0;
    // A Sound2DSettings for a Sound2D, a Sound3DSettings for a Sound3D: setting applies them.
    virtual bool SetSettings(const void* settings) = 0;
    virtual bool GetSettings(void* settings) = 0;
};

// The bits of Sound2DParams::flags / Sound3DParams::flags: which fields were given by the caller (the script's random
// values do not replace them).
enum eSoundParamFlags {
    SPF_Volume = 1,
    SPF_Pitch = 2,
    SPF_Position = 4,  // 2D: the pan
    SPF_Distances = 8,
};

// How a Sound2D sounds (Sound::SetSettings / GetSettings).
struct Sound2DSettings {
    float volume;
    float pan;      // 0 left .. 1 right
    int pitch;      // Hz added to baseRate
    int baseRate;   // the sound data's playback rate
    float volumeScale;  // Sound::SetVolumeScale
    SoundFade fade;
};

// What a Sound2D starts from (Sound::SetParams).
struct Sound2DParams {
    Sound2DParams() {
        settings.pitch = 0;
        settings.baseRate = 0;
        settings.pan = 0.5f;
        settings.volume = 1.0f;
        settings.volumeScale = 1.0f;
        settings.fade = SoundFade();
        Reset();
    }

    void Reset();

    int soundId;  // -2: the sound data loaded last (a file played from memory)
    bool streamed;
    int loopCount;  // Sound::SetLoop; -1 for a looping script with no delay between plays
    unsigned int priority;  // the voice stealers stop the lowest first
    Sound2DSettings settings;
    bool finished;  // Sound::IsFinished
    bool volumeFlag;
    Script2D* script;
    int flags;  // eSoundParamFlags
    float endTime;       // the audio system's time it last played out (a looping script then waits its delay); 0: none
    float nextPlayTime;  // when the delay is over; 0: none
    int variant;  // -2: a random one, -1: the first
    int position;  // the play position reported with reportStart
    bool reportStart;  // AudioSystem::m_startPosition follows the play position
};

// How a Sound3D sounds and where it is (Sound::SetSettings / GetSettings).
struct Sound3DSettings {
    Sound3DSettings() {
        Reset();
    }

    void Reset();

    NiPoint3 position;
    NiPoint3 lastPosition;    // before this update: the velocity is the difference
    NiPoint3 listenerOffset;  // a script-placed sound: where it is from the listener (it moves with the listener)
    float speed;              // a script-placed sound moves at this along front (per second)
    NiPoint3 front;
    NiPoint3 up;
    int coneInner;  // degrees
    int coneOuter;
    float coneOuterVolume;
    float minDistance;  // full volume within it
    float maxDistance;  // silent beyond it
    float volume;
    int pitch;     // Hz added to baseRate
    int baseRate;  // the sound data's playback rate
    float volumeScale;  // Sound::SetVolumeScale
    SoundFade fade;
};

// What a Sound3D starts from (Sound::SetParams).
struct Sound3DParams {
    Sound3DParams() : node(NULL) {
        Reset();
    }
    ~Sound3DParams();

    void Reset();

    int soundId;  // -2: the sound data loaded last
    bool streamed;
    int loopCount;
    unsigned int priority;
    Sound3DSettings settings;
    bool finished;
    bool volumeFlag;
    NiAVObjectPtr node;  // the sound follows it when set
    Script3D* script;
    int flags;  // eSoundParamFlags
    float endTime;
    float nextPlayTime;
    int variant;
};

// A sound played from a 2D script (Audio2DScripts.csv) or a file (59 slots). The pool makes them
// (SoundPool<Sound2D>::Grow); m_poolIndex is -1 while the sound is free.
class Sound2D : public Sound {
public:
    Sound2D() {
        m_hasParams = false;
        m_data = NULL;
        m_sample = -1;
        m_stream = -1;
        m_params.Reset();
        m_paused = false;
        m_playing = false;
        m_playTime = 0.0f;
        m_initialised = false;
#if defined(PIRATES_MODERN)
        m_traceName[0] = '\0';
        m_goldFile = false;
#endif
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        m_headphoneDry = false;
#endif
    }
    virtual ~Sound2D();

    virtual void Destroy();
    virtual bool HasParams();
    virtual bool Init(const char* name);
    virtual bool Shutdown();
    virtual bool IsInitialised();

    virtual void Update(float elapsed);
    virtual bool Play();
    virtual bool Pause();
    virtual bool ServiceStream();
    virtual bool Restart();
    virtual bool Halt();
    virtual int GetFadeState();
    virtual float UpdateFade(float time);
    virtual bool FadeOut(float time, float start, float paused, float level);
    virtual bool FadeIn(float time, float start, float paused, float level);
    virtual bool IsPlaying();
    virtual bool IsPaused();
    virtual bool IsLooping();
    virtual bool SetLoop(bool loop, int count);
    virtual DWORD GetDataSize();
    virtual void OnEnd();
    virtual bool IsFinished();
    virtual void Stop(bool finished);
    virtual bool SetVolume(float volume, bool fix);
    virtual bool GetVolume(float* volume);
    virtual bool SetPitch(int pitch);
    virtual bool GetPitch(int* pitch);
    virtual bool GetBaseRate(int* rate);
    virtual float GetVolumeScale();
    virtual void SetVolumeScale(float scale);
    virtual int GetSoundId();
    virtual bool IsStreamed();
    virtual int GetPosition();
    virtual bool SetPosition(int position);
    virtual bool GetVolumeFlag();
    virtual void SetVolumeFlag(bool value);
    virtual bool HasFlags(int flags);
    virtual void AddFlags(int flags);
    virtual void RemoveFlags(int flags);
    virtual void Clear();
    virtual bool Open(const char* name);
    virtual float GetPriority();
    virtual bool SetParams(const void* params);
    virtual bool GetParams(void* params);
    virtual bool SetSettings(const void* settings);
    virtual bool GetSettings(void* settings);

    // 0 (left) .. 1 (right), clamped.
    virtual bool SetPan(float pan);
    virtual bool GetPan(float* pan);
    // Hands a 3D position to the driver for the sample or stream.
    virtual bool SetLocation(NiPoint3 position);
    virtual void SetScript2D(Script2D* script);
    virtual Script2D* GetScript2D();
    // The script's random volume, pitch and pan, each unless the caller gave it (eSoundParamFlags).
    virtual void ApplyScript();
    // A looping script that has played out waits its delay, then plays again (a random variant).
    virtual void UpdateDelay();
    virtual void RandomizeVolume();
    virtual void RandomizePitch();
    virtual void RandomizePan();
    virtual int GetSample();  // the driver's handle of the Miles sample (its end callback finds the sound by it)
    virtual int GetStream();  // the driver's handle of the Miles stream of a streamed sound

    SoundFade& GetFade() {
        return m_params.settings.fade;
    }

    int m_poolIndex;
    SharedSoundData* m_data;
    int m_sample;  // -1: none
    int m_stream;  // -1: none
    Sound2DParams m_params;
    bool m_hasParams;
    bool m_initialised;
    bool m_playing;
    bool m_paused;
    float m_playTime;  // the audio system's time Play last ran (GetPriority)
#if defined(PIRATES_MODERN)
    char m_traceName[96];  // the file Open was given, for music-trace.log
    bool m_goldFile;       // Open was redirected to a Gold Music file
    float GetTraceMixVolume() { return GetMixVolume(); }  // the volume the driver gets
    int GetTraceChannel() { return m_params.script != NULL ? m_params.script->soundType : -1; }
#endif

private:
    // The driver's type and handle of the sound: its stream or its sample (AudioDriver::Open).
    int GetDriverType() const {
        return m_params.streamed ? 2 : 0;
    }
    int GetDriverHandle() const {
        return m_params.streamed ? m_stream : m_sample;
    }
    bool OpenSample(bool isMp3);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
public:
    // The music path (PrepareMusic's stream) is never an ambience bed and never sends to the reverb, whatever its script.
    void SetHeadphoneDry();

private:
    // The headphone audio's routing of this sound in the driver (ambience bed, reverb send): by its script, after every
    // open of the driver's sample or stream.
    void ApplyHeadphoneRouting();
    bool m_headphoneDry;
#endif
    // The volume the driver gets: the sound's, its scale and its script's volume channel.
    float GetMixVolume();
    void UpdateVolume();
};

// A sound played from a 3D script (Audio3DScripts.csv), at a position (67 slots); its bodies are in
// audio/Sound3D.cpp.
class Sound3D : public Sound {
public:
    Sound3D();
    virtual ~Sound3D();

    virtual void Destroy();
    virtual bool HasParams();
    virtual bool Init(const char* name);
    virtual bool Shutdown();
    virtual bool IsInitialised();

    virtual void Update(float elapsed);
    virtual bool Play();
    virtual bool Pause();
    virtual bool ServiceStream();
    virtual bool Restart();
    virtual bool Halt();
    virtual int GetFadeState();
    virtual float UpdateFade(float time);
    virtual bool FadeOut(float time, float start, float paused, float level);
    virtual bool FadeIn(float time, float start, float paused, float level);
    virtual bool IsPlaying();
    virtual bool IsPaused();
    virtual bool IsLooping();
    virtual bool SetLoop(bool loop, int count);
    virtual DWORD GetDataSize();
    virtual void OnEnd();
    virtual bool IsFinished();
    virtual void Stop(bool finished);
    virtual bool SetVolume(float volume, bool fix);
    virtual bool GetVolume(float* volume);
    virtual bool SetPitch(int pitch);
    virtual bool GetPitch(int* pitch);
    virtual bool GetBaseRate(int* rate);
    virtual float GetVolumeScale();
    virtual void SetVolumeScale(float scale);
    virtual int GetSoundId();
    virtual bool IsStreamed();
    virtual int GetPosition();
    virtual bool SetPosition(int position);
    virtual bool GetVolumeFlag();
    virtual void SetVolumeFlag(bool value);
    virtual bool HasFlags(int flags);
    virtual void AddFlags(int flags);
    virtual void RemoveFlags(int flags);
    virtual void Clear();
    virtual bool Open(const char* name);
    virtual float GetPriority();
    virtual bool SetParams(const void* params);
    virtual bool GetParams(void* params);
    virtual bool SetSettings(const void* settings);
    virtual bool GetSettings(void* settings);

    SoundFade& GetFade() {
        return m_params.settings.fade;
    }

    // The driver's volume: the sound's, lowered with the distance from the listener, times the scale and its
    // script's volume channel.
    virtual void UpdateVolume();
    virtual bool SetPosition3D(const NiPoint3& position);
    virtual bool GetPosition3D(NiPoint3* position);
    // Takes the node's world position when the sound follows a node.
    virtual void FollowNode();
    virtual bool SetSpeed(float speed);
    virtual bool GetSpeed(float* speed);
    // -1 leaves either as it is.
    virtual bool SetDistances(float minDistance, float maxDistance);
    virtual bool GetDistances(float* maxDistance, float* minDistance);
    // -1 leaves any of them as it is.
    virtual bool SetCone(int inner, int outer, float outerVolume);
    virtual bool GetCone(int* inner, int* outer, float* outerVolume);
    virtual bool SetOrientation(const NiPoint3& front, const NiPoint3& up);
    virtual bool GetOrientation(NiPoint3* front, NiPoint3* up);
    virtual void SetScript3D(Script3D* script);
    virtual Script3D* GetScript3D();
    // The script's random placement, distances, volume and pitch, each unless the caller gave it.
    virtual void ApplyScript();
    // A looping script that has played out waits its delay, then plays again; then a script-placed sound moves.
    virtual void UpdateDelay(float elapsed);
    virtual void RandomizeVolume();
    virtual void RandomizePitch();
    // A script-placed sound: a random distance and speed, from its start position type towards its end one.
    virtual void RandomizePlacement();
    virtual void RandomizeDistances();

    int m_poolIndex;
    SharedSoundData* m_data;
    int m_sample;  // -1: none
    int m_stream;  // -1: none
    Sound3DParams m_params;
    bool m_hasParams;
    bool m_initialised;
    bool m_playing;
    bool m_paused;
    float m_playTime;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    // The elevation the headphone audio renders a script-placed sound from, when its script is in the table of
    // Sound3D.cpp.
    bool m_hasElevation;
    float m_elevation;
    // How much of the sound goes to the reverb (before the scene's amount), by its script (Sound3D.cpp).
    float m_reverbSend;
#endif

private:
    // The driver's type and handle of the sound: its 3D stream or its 3D sample (AudioDriver::Open).
    int GetDriverType() const {
        return m_params.streamed ? 3 : 1;
    }
    int GetDriverHandle() const {
        return m_params.streamed ? m_stream : m_sample;
    }
    bool OpenSample();
    // The listener's position plus distance in the direction of the position type (ePositionType); the listener's
    // position for PT_None, (0, 0, 0) without a listener.
    NiPoint3 GetPlacement(int positionType, float distance);
    float GetListenerDistanceSquared();
    float GetMixVolume();
    // Moves a script-placed sound along its front at its speed.
    void Move(float elapsed);
    // Hands the driver the velocity from the last position (sounds placed by the caller only).
    void UpdateVelocity(float elapsed);
};

// Orders the sounds by how much they matter, least first: the audio system stops the first when it runs out of
// voices (AudioSystem::StealVoice2D / 3D).
struct Sound2DLess {
    bool operator()(Sound2D* a, Sound2D* b) const;
};
struct Sound3DLess {
    bool operator()(Sound3D* a, Sound3D* b) const;
};

// One track of the music player: the sound and the sound id and variant it was started with (the sound is still the
// track's while its GetSoundId agrees).
struct MusicTrack {
    void Reset() {
        sound = NULL;
        soundId = -1;
        variant = -1;
    }

    Sound2D* sound;
    int soundId;
    int variant;
};

struct MusicCue;  // audio/AudioControl.h

// The music player inside the audio system (AudioSystem::m_music): the current track and the one fading out.
class MusicPlayer {
public:
    void Reset() {
        m_current.sound = NULL;
        m_current.soundId = -1;
        m_current.variant = -1;
        m_next.sound = NULL;
        m_next.soundId = -1;
        m_next.variant = -1;
        m_positionCarried = false;
        m_volume = 1.0f;
        m_taperEnd = 0.0f;
        m_taperVolume = 1.0f;
#if defined(PIRATES_MODERN)
        m_goldMuted = false;
#endif
    }

    // Plays a 2D script as the music, cross-fading from the track playing over fadeTime seconds (split between the
    // two: with fullFadeOut, the old one fades out over fadeTime and the new one in over half of it; else the new one
    // fades in over a third and the old one out over the rest). The same script and variant again only sets the
    // volume (-1: the script's random volume). When both tracks have cues whose flag is set, the new track starts
    // where the old one is. *handle (may be NULL) gets the track's sound, NULL when it did not start.
    bool Play(int script, float volume, float pan, int pitch, bool loop, float fadeTime, bool fullFadeOut,
              Sound2D** handle, int variant, bool streamed, bool reportStart);
    // Stops both tracks at once (each through Stop(true) while it is still the track's sound).
    bool StopAll();
    void Update();
    // Either track is playing or paused.
    bool IsPlaying();
    // Keeps the music lowered until seconds from now (a script's "taper for soundtracks").
    void TaperFor(float seconds);
    // Stops the current track, fading it out over fadeTime seconds when that is positive (the next track then
    // stays as it is), else at once with the next one.
    bool Stop(float fadeTime);
    // Stops whichever track plays soundId.
    void StopSound(int soundId, float fadeTime);
    // 0..1; a volume of 0 or below is ignored.
    void SetVolume(float volume);
    // Both tracks' Sound::SetVolumeScale.
    void SetVolumeScale(float scale);
    // Both tracks have a cue in the table.
    bool CanCrossFade();
    // The index of soundId's cue; -1 when there is none.
    int FindCue(int soundId);

    // A track still playing its sound (the sound object may have gone back to the pool and be another's).
    static bool IsLive(const MusicTrack* track) {
        return track != NULL && track->sound != NULL && track->sound->GetSoundId() == track->soundId;
    }

    MusicTrack m_current;
    MusicTrack m_next;  // the track fading out
    MusicCue* m_cues;   // the caller's table (AC_SetMusicCues / AC_ClearMusicCues)
    int m_cueCount;
    bool m_positionCarried;  // set when a new track took over the old one's position; StopSound clears it
    float m_volume;
    float m_taperEnd;     // the audio system's time until which the music stays lowered
    float m_taperVolume;  // the level while it is lowered
#if defined(PIRATES_MODERN)
    bool m_goldMuted;  // silenced under a Gold one-off tune (Update)
#endif
};

// One sound scape playing: its sound, the scripts still to come (-1 when done) and where it plays.
struct SoundScapeInstance {
    // Starts the next script when one is pending.
    void Update();
    // Plays nothing.
    bool Reset();
    // Starts a script of scriptType (SCRIPT_2D, SCRIPT_3D) into sound; false for another type.
    bool PlayScript(int scriptType, int script, NiPoint3 position);

    // The first script still to come; -1 when none is.
    int FirstScript() const {
        for (int i = 0; i < SOUNDSCAPE_SCRIPT_COUNT; i++) {
            if (scripts[i] != -1) {
                return i;
            }
        }
        return -1;
    }

    Sound* sound;
    int scripts[SOUNDSCAPE_SCRIPT_COUNT];
    int scriptType;  // eScriptType of the scripts
    NiPoint3 position;
    bool active;
    bool startNext;  // the sound finished: Update starts the next script
};

enum {
    SOUNDSCAPE_INSTANCE_COUNT = 10,
};

// The sound scapes the audio system plays at once (AudioSystem::m_scapes).
struct SoundScapeSet {
    // Both empty the instances (the same code twice).
    bool Reset();
    void Clear();

    SoundScapeInstance instances[SOUNDSCAPE_INSTANCE_COUNT];
};

// The audio system's log lines: an error (returns false, for the caller to return) and a report.
bool AudioError(const char* format, ...);
void AudioReport(const char* format, ...);

#endif
