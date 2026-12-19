#ifndef AUDIO_AUDIODRIVER_H
#define AUDIO_AUDIODRIVER_H

#include <mss.h>
// Miles's YES / NO would turn NiTexture::FormatPrefs's enumerators into constants in every engine header included
// after this one; nothing here uses them.
#undef YES
#undef NO

#include <NiPoint3.h>

#include "game/GameTypes.h"

// What the audio driver calls when a sample or stream ends, with its voice index; and Miles' memory allocator
// (audio/SharedSoundData.h).
typedef void (*AudioEndCallback)(int voice);
typedef void* (*AudioAllocCallback)(size_t size);
typedef void (*AudioFreeCallback)(void* block);

// A 3D voice, the 3D listener, and the end callback of a 3D voice. Miles 6.6 plays positional sound through a 3D
// provider, and these are its objects. Miles 9.x has no providers: a 3D voice is an HSAMPLE on the digital driver
// that has been given a position, and the listener is the digital driver itself.
#ifdef PIRATES_MODERN
typedef HSAMPLE MilesSample3D;
typedef HDIGDRIVER MilesListener3D;
typedef AILSAMPLECB MilesSample3DCallback;
#else
typedef H3DSAMPLE MilesSample3D;
typedef H3DPOBJECT MilesListener3D;
typedef AIL3DSAMPLECB MilesSample3DCallback;
#endif

// The kinds of voice the driver keeps. Every slot that acts on a voice takes the kind and the voice's index (what
// Open returned; -1 is none).
enum eAudioVoiceType {
    AVT_Sample = 0,    // HSAMPLE on the digital driver, from a file image in memory
    AVT_Sample3D = 1,  // H3DSAMPLE on the 3D provider
    AVT_Stream = 2,    // HSTREAM on the digital driver, from a file
    // HSTREAM opened on the 3D provider's handle; none are ever made (CountVoices leaves the count 0).
    AVT_Stream3D = 3,
};

enum {
    MAX_DRIVER_SAMPLES = 64,  // CountVoices tries this many 2D and this many 3D samples
    MAX_DRIVER_STREAMS = 10,
};

const HPROVIDER NO_3D_PROVIDER = (HPROVIDER)-1;

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
// Config.ini's [Modern] HeadphoneAudio: how the 3D sounds are rendered (linux/miles/include/miles_ext.h).
enum eHeadphoneAudio {
    HEADPHONE_AUDIO_Off,        // the plain stereo pan, the original's
    HEADPHONE_AUDIO_Best,       // the best 3D back end the platform has (macOS: Apple Spatial Audio, else our HRTF)
    HEADPHONE_AUDIO_HrtfOnly,   // our own HRTF (software, on the stereo output), whatever else there is
    HEADPHONE_AUDIO_COUNT,
};
extern int g_headphoneAudio;
// What the Options row shows for a mode, and the mode its click selects next. On Linux the row is Off / On (the HRTF);
// on macOS Off / Apple Spatial / HRTF (just Off / HRTF where the Apple back end is not there).
const char* GetHeadphoneAudioName(int mode);
int NextHeadphoneAudio(int mode);
#endif

// One of the driver's Miles handles and whether it is free to hand out.
template <class H>
struct AudioVoice {
    H handle;
    bool free;
#ifdef PIRATES_MODERN
    bool endReported = false;  // streams: AudioDriver::Update has reported this play's end
#endif
};

// The low-level audio layer's interface: the Miles calls of AudioDriver, one slot per operation.
class AudioDriverBase {
public:
    AudioDriverBase() {}
    ~AudioDriverBase() {}

    // Counts and creates the voices (the 3D ones with use3D).
    virtual bool Init(int sampleRate, int bits, int channels, bool use3D);
    // Frees the voices; false when one kind could not be freed.
    virtual bool Shutdown(bool use3D);
    virtual bool Update(float elapsed);
    // Writes the DirectSound object Miles plays through to *directSound (nothing for NULL); returns NULL.
    virtual void* GetDirectSound(AILLPDIRECTSOUND* directSound) = 0;
    // Takes a voice of the type and gives it the sound: file is the file image (size bytes, an MP3 with isMp3) for a
    // sample, the file name for a stream. The voice's index, -1 when there is none or it could not be opened.
    virtual int Open(int type, const void* file, U32 size, bool isMp3) = 0;
    // Ends the voice and frees it.
    virtual void Close(int type, int index) = 0;
    virtual bool SetDistanceFactor(float factor) = 0;
    virtual bool SetRolloffFactor(float factor) = 0;
    virtual bool SetDopplerFactor(float factor) = 0;
    // The 3D listener (AudioListener).
    virtual bool InitListener() = 0;
    virtual bool ShutdownListener() = 0;
    virtual bool SetListenerPosition(float x, float y, float z) = 0;
    virtual bool SetListenerVelocity(float x, float y, float z) = 0;
    virtual bool SetListenerOrientation(float frontX, float frontY, float frontZ, float upX, float upY, float upZ) = 0;
    // Starts the voice from the beginning and registers the end callback of its type.
    virtual bool Play(int type, int index) = 0;
    virtual bool Pause(int type, int index) = 0;
    virtual bool SetPaused(int type, int index, bool paused) = 0;
    // Starts the voice from the beginning without registering the end callback.
    virtual bool Restart(int type, int index) = 0;
    // Refills a stream's buffers (streams only).
    virtual bool ServiceStream(int type, int index) = 0;
    virtual bool GetPlaybackRate(int type, int index, int* rate) = 0;
    virtual bool SetPlaybackRate(int type, int index, int rate) = 0;
    virtual bool GetLoopCount(int type, int index, int* count) = 0;
    virtual bool SetLoopCount(int type, int index, int count) = 0;
    virtual bool GetVolume(int type, int index, float* volume) = 0;
    // unused: ignored (the sounds pass a flag of their parameters).
    virtual bool SetVolume(int type, int index, float volume, bool unused) = 0;
    virtual bool GetPan(int type, int index, float* pan) = 0;
    virtual bool SetPan(int type, int index, float pan, bool unused) = 0;
    // The position played: bytes into a sample, milliseconds into a stream.
    virtual bool GetPosition(int type, int index, U32* position) = 0;
    virtual bool SetPosition(int type, int index, U32 position) = 0;
    virtual bool GetPosition3D(int type, int index, NiPoint3* position) = 0;
    virtual bool SetPosition3D(int type, int index, NiPoint3 position) = 0;
    virtual bool GetVelocity(int type, int index, NiPoint3* velocity) = 0;
    virtual bool SetVelocity(int type, int index, NiPoint3 velocity) = 0;
    virtual bool GetDistances(int type, int index, float* minDistance, float* maxDistance) = 0;
    virtual bool SetDistances(int type, int index, float minDistance, float maxDistance) = 0;
    virtual bool GetCone(int type, int index, int* innerAngle, int* outerAngle, float* outerVolume) = 0;
    virtual bool SetCone(int type, int index, int innerAngle, int outerAngle, float outerVolume) = 0;
    virtual bool GetOrientation(int type, int index, NiPoint3* front, NiPoint3* up) = 0;
    virtual bool SetOrientation(int type, int index, NiPoint3 front, NiPoint3 up) = 0;
    virtual void Reset() {}
    // How many voices of each kind to make: as many 2D and 3D samples as Miles hands out (at most 64 each), less the
    // streams one sound file can be opened as (at most 10); 60% of the rest are 3D samples (no more than were
    // available), the others 2D.
    virtual bool CountVoices() = 0;
    virtual bool CreateVoices(int type) = 0;
    virtual bool FreeVoices(int type) = 0;
    // A free voice of the type; -1 when there is none.
    virtual int AllocVoice(int type) = 0;
    virtual void FreeVoice(int type, int index) = 0;
    virtual bool CreateSamples() = 0;
    virtual bool FreeSamples() = 0;
    virtual bool Create3DSamples() = 0;
    virtual bool Free3DSamples() = 0;
    virtual bool CreateStreams() = 0;
    virtual bool FreeStreams() = 0;
    virtual bool Create3DStreams() = 0;
    virtual bool Free3DStreams() = 0;

    void SetCallbacks(AudioEndCallback sampleEnd, AudioEndCallback streamEnd, AudioEndCallback sample3DEnd,
                      AudioEndCallback stream3DEnd, AudioAllocCallback alloc, AudioFreeCallback free) {
        if (sampleEnd != NULL) {
            m_sampleEnd = sampleEnd;
        }
        if (streamEnd != NULL) {
            m_streamEnd = streamEnd;
        }
        if (sample3DEnd != NULL) {
            m_sample3DEnd = sample3DEnd;
        }
        if (stream3DEnd != NULL) {
            m_stream3DEnd = stream3DEnd;
        }
        if (alloc != NULL) {
            m_alloc = alloc;
        }
        if (free != NULL) {
            m_free = free;
        }
    }

    int m_unused4;  // nothing in the image sets or reads it
    int m_sampleCount;
    int m_streamCount;
    int m_sample3DCount;
    int m_stream3DCount;
    AudioEndCallback m_sampleEnd;
    AudioEndCallback m_streamEnd;
    AudioEndCallback m_sample3DEnd;
    AudioEndCallback m_stream3DEnd;
    AudioAllocCallback m_alloc;
    AudioFreeCallback m_free;
};

// The Miles 6.6 driver, the audio system's one instance (AudioSystem::m_driver): the digital driver,
// the 3D provider and listener, and the voices.
class AudioDriver : public AudioDriverBase {
public:
    AudioDriver() {}
    ~AudioDriver() {}

    // AIL_startup, AIL_open_digital_driver; with use3D, the 3D provider too.
    virtual bool Init(int sampleRate, int bits, int channels, bool use3D);
    // Closes the 3D provider (with use3D) and the driver, AIL_shutdown.
    virtual bool Shutdown(bool use3D);
#ifdef PIRATES_MODERN
    // Reports the streams that have played to their end (Miles 9.x does not call their end callback).
    virtual bool Update(float elapsed);
#endif
    virtual void* GetDirectSound(AILLPDIRECTSOUND* directSound);
    virtual int Open(int type, const void* file, U32 size, bool isMp3);
    virtual void Close(int type, int index);
    virtual bool SetDistanceFactor(float factor);
    virtual bool SetRolloffFactor(float factor);
    virtual bool SetDopplerFactor(float factor);
    virtual bool InitListener();
    virtual bool ShutdownListener();
    virtual bool SetListenerPosition(float x, float y, float z);
    // Sets nothing: true when there is a listener.
    virtual bool SetListenerVelocity(float x, float y, float z);
    virtual bool SetListenerOrientation(float frontX, float frontY, float frontZ, float upX, float upY, float upZ);
    virtual bool Play(int type, int index);
    virtual bool Pause(int type, int index);
    virtual bool SetPaused(int type, int index, bool paused);
    virtual bool Restart(int type, int index);
    virtual bool ServiceStream(int type, int index);
    virtual bool GetPlaybackRate(int type, int index, int* rate);
    virtual bool SetPlaybackRate(int type, int index, int rate);
    virtual bool GetLoopCount(int type, int index, int* count);
    virtual bool SetLoopCount(int type, int index, int count);
    virtual bool GetVolume(int type, int index, float* volume);
    virtual bool SetVolume(int type, int index, float volume, bool unused);
    // 2D samples and streams only (false for the 3D kinds).
    virtual bool GetPan(int type, int index, float* pan);
    virtual bool SetPan(int type, int index, float pan, bool unused);
    virtual bool GetPosition(int type, int index, U32* position);
    virtual bool SetPosition(int type, int index, U32 position);
    // The getters of the 3D slots read nothing: they return true.
    virtual bool GetPosition3D(int type, int index, NiPoint3* position);
    // The height is not passed on: Miles gets (x, y, 0).
    virtual bool SetPosition3D(int type, int index, NiPoint3 position);
    virtual bool GetVelocity(int type, int index, NiPoint3* velocity);
    virtual bool SetVelocity(int type, int index, NiPoint3 velocity);
    virtual bool GetDistances(int type, int index, float* minDistance, float* maxDistance);
    virtual bool SetDistances(int type, int index, float minDistance, float maxDistance);
    virtual bool GetCone(int type, int index, int* innerAngle, int* outerAngle, float* outerVolume);
    virtual bool SetCone(int type, int index, int innerAngle, int outerAngle, float outerVolume);
    virtual bool GetOrientation(int type, int index, NiPoint3* front, NiPoint3* up);
    virtual bool SetOrientation(int type, int index, NiPoint3 front, NiPoint3 up);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    // The elevation (degrees above the listener's horizon) a 3D sample is heard from by the headphone audio, whatever
    // its height; not a slot of the original's.
    bool SetElevation3D(int type, int index, float degrees);
    // The headphone audio's routing of a sample or stream (a 3D sample too): whether it is an ambience bed, and how much
    // of it goes to the reverb (before the scene's amount). Set after every open: a loaded voice starts with neither.
    bool SetAmbience2D(int type, int index, bool bed);
    bool SetReverbSend(int type, int index, float send);
    // The name audio-levels.log gives the voice (the file; a path is cut to its last part). A stream is named by its
    // open.
    bool SetDebugName(int type, int index, const char* name);
#endif
    virtual void Reset();
    virtual bool CountVoices();
    virtual bool CreateVoices(int type);
    virtual bool FreeVoices(int type);
    virtual int AllocVoice(int type);
    virtual void FreeVoice(int type, int index);
    virtual bool CreateSamples();
    virtual bool FreeSamples();
    virtual bool Create3DSamples();
    virtual bool Free3DSamples();
    virtual bool CreateStreams();
    virtual bool FreeStreams();
    virtual bool Create3DStreams();
    virtual bool Free3DStreams();

    HSAMPLE GetSample(int index) const {
#ifdef PIRATES_BUGFIX
        // The original bounds the index with <=, one past the array.
        return index >= 0 && index < m_sampleCount ? m_samples[index].handle : NULL;
#else
        return index >= 0 && index <= m_sampleCount ? m_samples[index].handle : NULL;
#endif
    }
    MilesSample3D GetSample3D(int index) const {
#ifdef PIRATES_BUGFIX
        return index >= 0 && index < m_sample3DCount ? m_samples3D[index].handle : NULL;
#else
        return index >= 0 && index <= m_sample3DCount ? m_samples3D[index].handle : NULL;
#endif
    }

    int m_unused30;  // Reset (slot 39) zeroes it; nothing reads it
    HDIGDRIVER m_digitalDriver;
    HPROVIDER m_provider3D;  // NO_3D_PROVIDER when none is open
    MilesListener3D m_listener;
    // What the driver registers with Miles: the end callbacks find the voice and call the AudioEndCallback of its
    // kind.
    AILSAMPLECB m_onSampleEnd;
    AILSTREAMCB m_onStreamEnd;
    MilesSample3DCallback m_on3DSampleEnd;
    AILSTREAMCB m_on3DStreamEnd;
    AILMEMALLOCCB m_milesAlloc;
    AILMEMFREECB m_milesFree;
    AudioVoice<HSAMPLE>* m_samples;
    AudioVoice<MilesSample3D>* m_samples3D;
    AudioVoice<HSTREAM>* m_streams;
    AudioVoice<HSTREAM>* m_streams3D;

private:
    // Enumerates Miles' 3D providers into g_3DProviders and opens the one the settings name, else the first of a
    // fixed list that opens; NO_3D_PROVIDER when none does.
    static HPROVIDER Open3DProvider();
    static void Enumerate3DProviders();
    static S32 SetSampleFile(HSAMPLE sample, const void* file, U32 size, bool isMp3);
    // Sets the volume of a stream and keeps its pan.
    static void SetStreamVolume(HSTREAM stream, float volume);
    // A 2D sample or a stream's sample is handed to the 3D calls as a 3D object.
    static void SetSamplePosition3D(HSAMPLE sample, NiPoint3 position);
    static void SetStreamPosition3D(HSTREAM stream, NiPoint3 position);
    static void SetSampleVelocity(MilesSample3D sample, NiPoint3 velocity);
    static void SetStreamVelocity(HSTREAM stream, NiPoint3 velocity);
    static void SetSampleCone(MilesSample3D sample, int innerAngle, int outerAngle, float outerVolume);
    static void SetStreamCone(HSTREAM stream, int innerAngle, int outerAngle, float outerVolume);
    static void SetSampleOrientation(MilesSample3D sample, NiPoint3 front, NiPoint3 up);
    static void SetStreamOrientation(HSTREAM stream, NiPoint3 front, NiPoint3 up);
    int FindFreeSample();
    int FindFreeSample3D();
    int FindFreeStream();
    int FindFreeStream3D();
    void CloseStream(int index);
    void CloseStream3D(int index);
    // Miles' callbacks: they reach the driver through g_audioSystem.
    static void AILCALLBACK MilesSampleEnd(HSAMPLE sample);
    static void AILCALLBACK Miles3DSampleEnd(MilesSample3D sample);
    static void AILCALLBACK MilesStreamEnd(HSTREAM stream);
    static void AILCALLBACK Miles3DStreamEnd(HSTREAM stream);
#ifdef PIRATES_MODERN
    // Miles 9.x's allocator callback takes a pointer-sized size.
    static void* AILCALLBACK MilesAlloc(UINTa size);
#else
    static void* AILCALLBACK MilesAlloc(U32 size);
#endif
    static void AILCALLBACK MilesFree(void* block);
};

#endif
