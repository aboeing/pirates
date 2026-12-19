#include "audio/AudioDriver.h"

#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
#include <miles_ext.h>
#endif

#include "audio/AudioSystem.h"
#if defined(PIRATES_MODERN)
#include "audio/GoldMusic.h"
#endif
#include "game/GameGlobals.h"

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
int g_headphoneAudio = HEADPHONE_AUDIO_Off;

const char* GetHeadphoneAudioName(int mode) {
    if (mode == HEADPHONE_AUDIO_Off) {
        return "Off";
    }
#if defined(PIRATES_MACOS)
    // 1 is Apple's where it exists, our HRTF where not.
    return mode == HEADPHONE_AUDIO_Best && MilesAppleSpatialAvailable() ? "Apple Spatial" : "HRTF";
#else
    return "On";
#endif
}

int NextHeadphoneAudio(int mode) {
#if defined(PIRATES_MACOS)
    if (mode == HEADPHONE_AUDIO_Off) {
        return MilesAppleSpatialAvailable() ? HEADPHONE_AUDIO_Best : HEADPHONE_AUDIO_HrtfOnly;
    }
    return mode == HEADPHONE_AUDIO_Best && MilesAppleSpatialAvailable() ? HEADPHONE_AUDIO_HrtfOnly : HEADPHONE_AUDIO_Off;
#else
    return mode == HEADPHONE_AUDIO_Off ? HEADPHONE_AUDIO_Best : HEADPHONE_AUDIO_Off;
#endif
}
#endif

bool g_3DProviderUsable[MAX_3D_PROVIDERS];
unsigned int g_3DProviders[MAX_3D_PROVIDERS];
char* g_3DProviderNames[MAX_3D_PROVIDERS];
unsigned int g_3DProviderCount;

// The 3D providers tried, in this order, when the settings name none or the one they name does not open.
static const char* s_preferred3DProviders[] = {
    "Miles Fast 2D Positional Audio",
    "Creative Labs EAX 3 (TM)",
    "Creative Labs EAX 2 (TM)",
    "Creative Labs EAX (TM)",
    "Dolby Surround",
    "DirectSound3D Hardware Support",
    "Aureal A3D Interactive (TM)",
    "Aureal A3D 2.0 (TM)",
    NULL,
};

// What mss.lib 6.6a's MSS_auto_cleanup registers (6.6a's mss.h calls it from its AIL_startup macro; 6.6g's has the
// call commented out): Miles is shut down at exit even when the driver never is.
static void __cdecl ShutdownMilesAtExit() {
    AIL_shutdown();
}

#ifdef PIRATES_MODERN
// The one 3D provider Enumerate3DProviders reports for Miles 9.x: any value but NO_3D_PROVIDER.
static const unsigned int BUILT_IN_3D_PROVIDER = 1;
#endif

HPROVIDER AudioDriver::Open3DProvider() {
    Enumerate3DProviders();
    const char* wanted = g_audioSystem.m_settings.m_3dDriverName.m_chars;
    unsigned int i;
    if (*wanted != '\0') {
        for (i = 0; i < g_3DProviderCount; i++) {
#ifdef PIRATES_MODERN
            // Miles 9.x: there is nothing to open (Enumerate3DProviders).
            if (strcmp(wanted, Get3DProviderName(i)) == 0) {
#else
            if (strcmp(wanted, Get3DProviderName(i)) == 0 && AIL_open_3D_provider(Get3DProvider(i)) == M3D_NOERR) {
#endif
                return Get3DProvider(i);
            }
        }
    }
    for (const char** name = s_preferred3DProviders; *name != NULL; name++) {
        for (i = 0; i < g_3DProviderCount; i++) {
#ifdef PIRATES_MODERN
            if (strcmp(*name, Get3DProviderName(i)) == 0) {
#else
            if (strcmp(*name, Get3DProviderName(i)) == 0 && AIL_open_3D_provider(Get3DProvider(i)) == M3D_NOERR) {
#endif
                return Get3DProvider(i);
            }
        }
    }
    return NO_3D_PROVIDER;
}

#ifndef PIRATES_MODERN
// Opens and closes the provider: whether it can be used.
static __forceinline bool Test3DProvider(unsigned int i) {
    if (i >= g_3DProviderCount) {
        return false;
    }
    bool usable = AIL_open_3D_provider(g_3DProviders[i]) == M3D_NOERR;
    AIL_close_3D_provider(Get3DProvider(i));
    return usable;
}
#endif

void AudioDriver::Enumerate3DProviders() {
#ifdef PIRATES_MODERN
    // Miles 9.x has no 3D providers: the digital driver positions every HSAMPLE that is given a position. One
    // provider is reported, usable, under the name of the one the original opens when the settings name none (the
    // first of s_preferred3DProviders), so Open3DProvider finds it whatever the config file names, and the options
    // page's 3D sound row works unchanged: it offers that provider as its "Default" line and nothing else.
    g_3DProviderCount = 1;
    g_3DProviders[0] = BUILT_IN_3D_PROVIDER;
    g_3DProviderNames[0] = (char*)s_preferred3DProviders[0];
    g_3DProviderUsable[0] = true;
    memset(&g_3DProviderUsable[1], 0, MAX_3D_PROVIDERS - 1);
    memset(&g_3DProviderNames[1], 0, (MAX_3D_PROVIDERS - 1) * sizeof(char*));
#else
    HPROENUM next = HPROENUM_FIRST;
    g_3DProviderCount = 0;
    while (AIL_enumerate_3D_providers(&next, &g_3DProviders[g_3DProviderCount],
                                      &g_3DProviderNames[g_3DProviderCount])) {
        if (g_3DProviderCount >= MAX_3D_PROVIDERS) {
            return;
        }
        unsigned int i = g_3DProviderCount++;
        bool usable = Test3DProvider(i);
#ifdef PIRATES_BUGFIX
        // The original stores the flag one past its provider (the count, already incremented): the options page
        // showed each provider usable or not by the one before it, and a 64th provider's flag overwrote
        // g_3DProviders[0].
        g_3DProviderUsable[i] = usable;
#else
        g_3DProviderUsable[g_3DProviderCount] = usable;
#endif
    }
    if (g_3DProviderCount < MAX_3D_PROVIDERS) {
        memset(&g_3DProviderUsable[g_3DProviderCount], 0, MAX_3D_PROVIDERS - g_3DProviderCount);
        memset(&g_3DProviderNames[g_3DProviderCount], 0, (MAX_3D_PROVIDERS - g_3DProviderCount) * sizeof(char*));
    }
#endif
}

S32 AudioDriver::SetSampleFile(HSAMPLE sample, const void* file, U32 size, bool isMp3) {
    if (isMp3) {
        return AIL_set_named_sample_file(sample, ".mp3", file, size, 0);
    }
    return AIL_set_named_sample_file(sample, ".wav", file, size, 0);
}

#ifdef PIRATES_MODERN
// Miles 9.x's AIL_set_sample_volume_pan takes the volume to the power 10/6, so one below 0 is NaN, and a NaN level
// mixes the voice at a gain of -2^31/2048 (its scale's integer conversion). The game asks for below 0:
// Sound3D::GetMixVolume subtracts the distance fade from the volume without a floor, so a quiet sound part of the
// way to its cut-off distance (a port's ambience) went negative. 6.6's 3D providers took that as silence.
static inline float MilesVolume(float volume) {
    if (!(volume > 0.0f)) {
        return 0.0f;
    }
    return volume < 1.0f ? volume : 1.0f;
}
#endif

void AudioDriver::SetStreamVolume(HSTREAM stream, float volume) {
    float oldVolume;
#ifdef PIRATES_MODERN
    volume = MilesVolume(volume);
#endif
    float pan;
#ifdef PIRATES_MODERN
    // Miles 9.x: a stream's volume is its sample's (6.6's stream calls forwarded to the same sample).
    HSAMPLE sample = AIL_stream_sample_handle(stream);
    AIL_sample_volume_pan(sample, &oldVolume, &pan);
    AIL_set_sample_volume_pan(sample, volume, pan);
#else
    AIL_stream_volume_pan(stream, &oldVolume, &pan);
    AIL_set_stream_volume_pan(stream, volume, pan);
#endif
}

// The helpers below that hand a 2D sample or a stream's sample to Miles 6.6's 3D object calls make no Miles call in
// the modern build. That sample is not one of the 3D provider's objects, so in 6.6 it never got a position, velocity,
// cone or orientation; in Miles 9.x the same calls on an HSAMPLE would make it a 3D sound (NOTES 2026-11-13, the
// audio port).

void AudioDriver::SetSamplePosition3D(HSAMPLE sample, NiPoint3 position) {
#ifndef PIRATES_MODERN
    AIL_set_3D_position((H3DPOBJECT)sample, position.x, position.y, 0.0f);
#endif
}

void AudioDriver::SetStreamPosition3D(HSTREAM stream, NiPoint3 position) {
#ifndef PIRATES_MODERN
    AIL_set_3D_position((H3DPOBJECT)stream->samp, position.x, position.y, 0.0f);
#endif
}

void AudioDriver::SetSampleVelocity(MilesSample3D sample, NiPoint3 velocity) {
#ifdef PIRATES_MODERN
    AIL_set_sample_3D_velocity_vector(sample, velocity.x, velocity.y, velocity.z);
#else
    AIL_set_3D_velocity_vector(sample, velocity.x, velocity.y, velocity.z);
#endif
}

void AudioDriver::SetStreamVelocity(HSTREAM stream, NiPoint3 velocity) {
#ifndef PIRATES_MODERN
    AIL_set_3D_velocity_vector((H3DPOBJECT)stream->samp, velocity.x, velocity.y, velocity.z);
#endif
}

void AudioDriver::SetSampleCone(MilesSample3D sample, int innerAngle, int outerAngle, float outerVolume) {
#ifdef PIRATES_MODERN
    AIL_set_sample_3D_cone(sample, (float)innerAngle, (float)outerAngle, outerVolume);
#else
    AIL_set_3D_sample_cone(sample, (float)innerAngle, (float)outerAngle, outerVolume);
#endif
}

void AudioDriver::SetStreamCone(HSTREAM stream, int innerAngle, int outerAngle, float outerVolume) {
#ifndef PIRATES_MODERN
    AIL_set_3D_sample_cone((H3DSAMPLE)stream->samp, (float)innerAngle, (float)outerAngle, outerVolume);
#endif
}

void AudioDriver::SetSampleOrientation(MilesSample3D sample, NiPoint3 front, NiPoint3 up) {
#ifdef PIRATES_MODERN
    AIL_set_sample_3D_orientation(sample, front.x, front.y, front.z, up.x, up.y, up.z);
#else
    AIL_set_3D_orientation(sample, front.x, front.y, front.z, up.x, up.y, up.z);
#endif
}

void AudioDriver::SetStreamOrientation(HSTREAM stream, NiPoint3 front, NiPoint3 up) {
#ifndef PIRATES_MODERN
    AIL_set_3D_orientation((H3DPOBJECT)stream->samp, front.x, front.y, front.z, up.x, up.y, up.z);
#endif
}

bool AudioDriver::Init(int sampleRate, int bits, int channels, bool use3D) {
    m_digitalDriver = NULL;
    m_provider3D = NO_3D_PROVIDER;
    m_samples = NULL;
    m_samples3D = NULL;
    m_streams = NULL;
    m_streams3D = NULL;
#ifdef PIRATES_MODERN
    // Miles 9.x loads its codecs (the MP3 decoder) from here, relative to the Miles DLL's directory; the build copies
    // 9.3's into miles9\ next to the exe (pirates.vcxproj). The game folder's Miles\ (the same folder as "miles":
    // names are case-insensitive) holds the original's 6.6 plugins in Miles\win32, which 9.3 cannot use.
    AIL_set_redist_directory("miles9");
#else
    AIL_set_redist_directory(".\\Miles\\win32");
#endif
    m_onSampleEnd = MilesSampleEnd;
    m_on3DSampleEnd = Miles3DSampleEnd;
    m_onStreamEnd = MilesStreamEnd;
    m_on3DStreamEnd = Miles3DStreamEnd;
    m_milesAlloc = MilesAlloc;
    m_milesFree = MilesFree;
    AIL_mem_use_malloc(m_milesAlloc);
    AIL_mem_use_free(m_milesFree);
    atexit(ShutdownMilesAtExit);
    AIL_startup();
#ifdef PIRATES_MODERN
    // Miles 9.x keeps DIG_DS_MIX_FRAGMENT_CNT fragments mixed ahead of the DirectSound cursor, 48 by default, and
    // rounds a fragment up to 256 sample frames: 11.6 ms at the game's 22050 Hz, so every sound came out about 0.6 s
    // after it was started. 6.6 kept 8 fragments of 8 ms (about 95 ms measured). Six fragments come within 10 ms of
    // that and leave the mixer thread at least 6.6's margin before it underruns. Set after AIL_startup, which resets
    // the preferences.
    AIL_set_preference(DIG_DS_MIX_FRAGMENT_CNT, 6);
#endif
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    // The back end is chosen as the driver opens.
    MilesSetHeadphoneMode(g_headphoneAudio);
#endif
    m_digitalDriver = AIL_open_digital_driver(sampleRate, bits, channels, 0);
    if (m_digitalDriver == NULL) {
        return false;
    }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    fprintf(stderr, "pirates64: audio back end: %s\n", MilesActiveAudioBackend());
    GoldMusicAudioCaptureStart();
#endif
#ifdef PIRATES_MODERN
    // Miles 9.x leaves the driver's 3D falloff power at 0 and divides by its square root, so every 3D sound is silent
    // until it is set (NOTES, med2's port); 1 is constant-power panning. NULL / 0 keep the default speakers.
    AIL_set_speaker_configuration(m_digitalDriver, NULL, 0, 1.0f);
#endif
    if (use3D) {
        m_provider3D = Open3DProvider();
        if (m_provider3D == NO_3D_PROVIDER) {
            return false;
        }
    }
    return AudioDriverBase::Init(sampleRate, bits, channels, use3D);
}

bool AudioDriver::Shutdown(bool use3D) {
    AudioDriverBase::Shutdown(use3D);
    if (use3D && m_provider3D != NO_3D_PROVIDER) {
#ifndef PIRATES_MODERN
        AIL_close_3D_provider(m_provider3D);
#endif
        m_provider3D = NO_3D_PROVIDER;
    }
    if (m_digitalDriver != NULL) {
        AIL_close_digital_driver(m_digitalDriver);
        m_digitalDriver = NULL;
    }
    AIL_shutdown();
    return true;
}

void* AudioDriver::GetDirectSound(AILLPDIRECTSOUND* directSound) {
#ifdef PIRATES_MODERN
    // Miles 9.x has no DirectSound object to share. Bink plays through the digital driver instead, so that is what is
    // handed out (BinkMovie::UseDirectSound gives it to BinkSoundUseMiles).
    if (directSound != NULL) {
        *directSound = m_digitalDriver;
    }
#else
    AIL_get_DirectSound_info(NULL, directSound, NULL);
#endif
    return NULL;
}

int AudioDriver::Open(int type, const void* file, U32 size, bool isMp3) {
    int index = AllocVoice(type);
    switch (type) {
    case AVT_Sample:
        if (index == -1) {
            break;
        }
        if (SetSampleFile(GetSample(index), file, size, isMp3) == 0) {
            FreeVoice(AVT_Sample, index);
            return -1;
        }
        break;
    case AVT_Sample3D:
        if (index == -1) {
            break;
        }
#ifdef PIRATES_MODERN
        // Miles 6.6's 3D sample (the provider's set_3D_sample_data) took a mono PCM .wav and failed on anything else;
        // 9.x's AIL_set_sample_file would also take stereo, ADPCM or MP3.
        AILSOUNDINFO info;
        if (AIL_WAV_info(file, &info) == 0 || info.format != WAVE_FORMAT_PCM || info.channels != 1 ||
            AIL_set_sample_file(GetSample3D(index), file, 0) == 0) {
#else
        if (AIL_set_3D_sample_file(GetSample3D(index), file) == 0) {
#endif
            FreeVoice(AVT_Sample3D, index);
            return -1;
        }
        break;
    case AVT_Stream:
        if (index == -1) {
            break;
        }
        m_streams[index].handle = AIL_open_stream(m_digitalDriver, (const char*)file, 0);
        if (m_streams[index].handle == NULL) {
            FreeVoice(AVT_Stream, index);
            return -1;
        }
        m_streams[index].free = false;
#ifdef PIRATES_MODERN
        m_streams[index].endReported = false;
#endif
        break;
    case AVT_Stream3D:
        if (index == -1) {
            break;
        }
        m_streams3D[index].handle = AIL_open_stream((HDIGDRIVER)m_provider3D, (const char*)file, 0);
        if (m_streams3D[index].handle == NULL) {
            FreeVoice(AVT_Stream3D, index);
            return -1;
        }
        m_streams3D[index].free = false;
#ifdef PIRATES_MODERN
        m_streams3D[index].endReported = false;
#endif
        break;
    }
    return index;
}

void AudioDriver::Close(int type, int index) {
    switch (type) {
    case AVT_Sample:
        AIL_end_sample(GetSample(index));
        break;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        AIL_end_sample(GetSample3D(index));
#else
        AIL_end_3D_sample(GetSample3D(index));
#endif
        break;
    case AVT_Stream:
        AIL_pause_stream(m_streams[index].handle, 1);
        break;
    case AVT_Stream3D:
        AIL_pause_stream(m_streams3D[index].handle, 1);
        break;
    }
    FreeVoice(type, index);
}

// Miles 9.x: the three factors belong to the digital driver, not to a provider.
bool AudioDriver::SetDistanceFactor(float factor) {
#ifdef PIRATES_MODERN
    AIL_set_3D_distance_factor(m_digitalDriver, factor);
#else
    AIL_set_3D_distance_factor(m_provider3D, factor);
#endif
    return true;
}

bool AudioDriver::SetRolloffFactor(float factor) {
#ifdef PIRATES_MODERN
    AIL_set_3D_rolloff_factor(m_digitalDriver, factor);
#else
    AIL_set_3D_rolloff_factor(m_provider3D, factor);
#endif
    return true;
}

bool AudioDriver::SetDopplerFactor(float factor) {
#ifdef PIRATES_MODERN
    AIL_set_3D_doppler_factor(m_digitalDriver, factor);
#else
    AIL_set_3D_doppler_factor(m_provider3D, factor);
#endif
    return true;
}

bool AudioDriver::InitListener() {
    if (m_provider3D == NO_3D_PROVIDER) {
        return false;
    }
#ifdef PIRATES_MODERN
    // Miles 9.x: the listener is the digital driver.
    m_listener = m_digitalDriver;
#else
    m_listener = AIL_open_3D_listener(m_provider3D);
#endif
    return m_listener != NULL;
}

bool AudioDriver::ShutdownListener() {
    if (m_listener != NULL) {
#ifndef PIRATES_MODERN
        AIL_close_3D_listener(m_listener);
#endif
        m_listener = NULL;
    }
    return true;
}

bool AudioDriver::SetListenerPosition(float x, float y, float z) {
    if (m_listener == NULL) {
        return false;
    }
#ifdef PIRATES_MODERN
    AIL_set_listener_3D_position(m_listener, x, y, z);
#else
    AIL_set_3D_position(m_listener, x, y, z);
#endif
    return true;
}

bool AudioDriver::SetListenerVelocity(float x, float y, float z) {
    return m_listener != NULL;
}

bool AudioDriver::SetListenerOrientation(float frontX, float frontY, float frontZ, float upX, float upY, float upZ) {
    if (m_listener == NULL) {
        return false;
    }
#ifdef PIRATES_MODERN
    AIL_set_listener_3D_orientation(m_listener, frontX, frontY, frontZ, upX, upY, upZ);
#else
    AIL_set_3D_orientation(m_listener, frontX, frontY, frontZ, upX, upY, upZ);
#endif
    return true;
}

bool AudioDriver::Play(int type, int index) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        AIL_start_sample(GetSample(index));
        AIL_register_EOS_callback(GetSample(index), m_onSampleEnd);
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        // Miles 9.x calls an HSAMPLE's end callback where 6.6's provider called its 3D one: from the mixer, or from
        // AIL_end_sample on the caller's thread (NOTES 2026-11-13, the audio port).
        AIL_start_sample(GetSample3D(index));
        AIL_register_EOS_callback(GetSample3D(index), m_on3DSampleEnd);
#else
        AIL_start_3D_sample(GetSample3D(index));
        AIL_register_3D_EOS_callback(GetSample3D(index), m_on3DSampleEnd);
#endif
        return true;
    case AVT_Stream:
        AIL_start_stream(m_streams[index].handle);
#ifdef PIRATES_MODERN
        // The end is polled (Update); 9.x would call this callback for a preloaded stream only, and twice is wrong.
        m_streams[index].endReported = false;
#else
        AIL_register_stream_callback(m_streams[index].handle, m_onStreamEnd);
#endif
        return true;
    case AVT_Stream3D:
        AIL_start_stream(m_streams3D[index].handle);
#ifdef PIRATES_MODERN
        m_streams3D[index].endReported = false;
#else
        AIL_register_stream_callback(m_streams3D[index].handle, m_on3DStreamEnd);
#endif
        return true;
    }
    return true;
}

bool AudioDriver::Pause(int type, int index) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        AIL_stop_sample(GetSample(index));
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        AIL_stop_sample(GetSample3D(index));
#else
        AIL_stop_3D_sample(GetSample3D(index));
#endif
        return true;
    case AVT_Stream:
        AIL_pause_stream(m_streams[index].handle, 1);
        return true;
    case AVT_Stream3D:
        AIL_pause_stream(m_streams3D[index].handle, 1);
        return true;
    }
    return true;
}

bool AudioDriver::SetPaused(int type, int index, bool paused) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        if (paused) {
            AIL_stop_sample(GetSample(index));
        } else {
            AIL_resume_sample(GetSample(index));
        }
        return true;
    case AVT_Sample3D:
        if (paused) {
#ifdef PIRATES_MODERN
            AIL_stop_sample(GetSample3D(index));
#else
            AIL_stop_3D_sample(GetSample3D(index));
#endif
        } else {
#ifdef PIRATES_MODERN
            AIL_resume_sample(GetSample3D(index));
#else
            AIL_resume_3D_sample(GetSample3D(index));
#endif
        }
        return true;
    case AVT_Stream:
        AIL_pause_stream(m_streams[index].handle, paused);
        return true;
    case AVT_Stream3D:
        AIL_pause_stream(m_streams3D[index].handle, paused);
        return true;
    }
    return true;
}

bool AudioDriver::Restart(int type, int index) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        AIL_start_sample(GetSample(index));
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        AIL_start_sample(GetSample3D(index));
#else
        AIL_start_3D_sample(GetSample3D(index));
#endif
        return true;
    case AVT_Stream:
        AIL_start_stream(m_streams[index].handle);
#ifdef PIRATES_MODERN
        m_streams[index].endReported = false;
#endif
        return true;
    case AVT_Stream3D:
        AIL_start_stream(m_streams3D[index].handle);
#ifdef PIRATES_MODERN
        m_streams3D[index].endReported = false;
#endif
        return true;
    }
    return true;
}

bool AudioDriver::ServiceStream(int type, int index) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Stream:
        AIL_service_stream(m_streams[index].handle, 1);
        return true;
    case AVT_Stream3D:
        AIL_service_stream(m_streams3D[index].handle, 1);
        return true;
    }
    return false;
}

bool AudioDriver::GetPlaybackRate(int type, int index, int* rate) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        *rate = AIL_sample_playback_rate(GetSample(index));
        return true;
#ifdef PIRATES_MODERN
    // Miles 9.x: a stream's rate is its sample's.
    case AVT_Sample3D:
        *rate = AIL_sample_playback_rate(GetSample3D(index));
        return true;
    case AVT_Stream:
        *rate = AIL_sample_playback_rate(AIL_stream_sample_handle(m_streams[index].handle));
        return true;
    case AVT_Stream3D:
        *rate = AIL_sample_playback_rate(AIL_stream_sample_handle(m_streams3D[index].handle));
        return true;
#else
    case AVT_Sample3D:
        *rate = AIL_3D_sample_playback_rate(GetSample3D(index));
        return true;
    case AVT_Stream:
        *rate = AIL_stream_playback_rate(m_streams[index].handle);
        return true;
    case AVT_Stream3D:
        *rate = AIL_stream_playback_rate(m_streams3D[index].handle);
        return true;
#endif
    }
    return true;
}

bool AudioDriver::SetPlaybackRate(int type, int index, int rate) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        AIL_set_sample_playback_rate(GetSample(index), rate);
        return true;
#ifdef PIRATES_MODERN
    case AVT_Sample3D:
        AIL_set_sample_playback_rate(GetSample3D(index), rate);
        return true;
    case AVT_Stream:
        AIL_set_sample_playback_rate(AIL_stream_sample_handle(m_streams[index].handle), rate);
        return true;
    case AVT_Stream3D:
        AIL_set_sample_playback_rate(AIL_stream_sample_handle(m_streams3D[index].handle), rate);
        return true;
#else
    case AVT_Sample3D:
        AIL_set_3D_sample_playback_rate(GetSample3D(index), rate);
        return true;
    case AVT_Stream:
        AIL_set_stream_playback_rate(m_streams[index].handle, rate);
        return true;
    case AVT_Stream3D:
        AIL_set_stream_playback_rate(m_streams3D[index].handle, rate);
        return true;
#endif
    }
    return true;
}

bool AudioDriver::GetLoopCount(int type, int index, int* count) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        *count = AIL_sample_loop_count(GetSample(index));
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        *count = AIL_sample_loop_count(GetSample3D(index));
#else
        *count = AIL_3D_sample_loop_count(GetSample3D(index));
#endif
        return true;
    case AVT_Stream:
        *count = AIL_stream_loop_count(m_streams[index].handle);
        return true;
    case AVT_Stream3D:
        *count = AIL_stream_loop_count(m_streams3D[index].handle);
        return true;
    }
    return true;
}

bool AudioDriver::SetLoopCount(int type, int index, int count) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        AIL_set_sample_loop_count(GetSample(index), count);
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        AIL_set_sample_loop_count(GetSample3D(index), count);
#else
        AIL_set_3D_sample_loop_count(GetSample3D(index), count);
#endif
        return true;
    case AVT_Stream:
        AIL_set_stream_loop_count(m_streams[index].handle, count);
        return true;
    case AVT_Stream3D:
        AIL_set_stream_loop_count(m_streams3D[index].handle, count);
        return true;
    }
    return true;
}

bool AudioDriver::GetVolume(int type, int index, float* volume) {
    if (index == -1) {
        return false;
    }
    float pan;
    switch (type) {
    case AVT_Sample:
        AIL_sample_volume_pan(GetSample(index), volume, &pan);
        return true;
#ifdef PIRATES_MODERN
    case AVT_Sample3D:
        AIL_sample_volume_pan(GetSample3D(index), volume, &pan);
        return true;
    case AVT_Stream:
        AIL_sample_volume_pan(AIL_stream_sample_handle(m_streams[index].handle), volume, &pan);
        return true;
    case AVT_Stream3D:
        AIL_sample_volume_pan(AIL_stream_sample_handle(m_streams3D[index].handle), volume, &pan);
        return true;
#else
    case AVT_Sample3D:
        *volume = AIL_3D_sample_volume(GetSample3D(index));
        return true;
    case AVT_Stream:
        AIL_stream_volume_pan(m_streams[index].handle, volume, &pan);
        return true;
    case AVT_Stream3D:
        AIL_stream_volume_pan(m_streams3D[index].handle, volume, &pan);
        return true;
#endif
    }
    return true;
}

bool AudioDriver::SetVolume(int type, int index, float volume, bool unused) {
    if (index == -1) {
        return false;
    }
#ifdef PIRATES_MODERN
    volume = MilesVolume(volume);
#endif
    float pan;
    switch (type) {
    case AVT_Sample:
        GetPan(AVT_Sample, index, &pan);
        AIL_set_sample_volume_pan(GetSample(index), volume, pan);
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        // A 3D voice's pan is never set (SetPan refuses the 3D kinds): it stays at the centre, 0.5.
        AIL_set_sample_volume_pan(GetSample3D(index), volume, 0.5f);
#else
        AIL_set_3D_sample_volume(GetSample3D(index), volume);
#endif
        return true;
    case AVT_Stream:
        GetPan(AVT_Stream, index, &pan);
#ifdef PIRATES_MODERN
        AIL_set_sample_volume_pan(AIL_stream_sample_handle(m_streams[index].handle), volume, pan);
#else
        AIL_set_stream_volume_pan(m_streams[index].handle, volume, pan);
#endif
        return true;
    case AVT_Stream3D:
        SetStreamVolume(m_streams3D[index].handle, volume);
        return true;
    }
    return true;
}

bool AudioDriver::GetPan(int type, int index, float* pan) {
    if (index == -1) {
        return false;
    }
    float volume;
    switch (type) {
    case AVT_Sample:
        AIL_sample_volume_pan(GetSample(index), &volume, pan);
        return true;
    case AVT_Stream:
#ifdef PIRATES_MODERN
        AIL_sample_volume_pan(AIL_stream_sample_handle(m_streams[index].handle), &volume, pan);
#else
        AIL_stream_volume_pan(m_streams[index].handle, &volume, pan);
#endif
        return true;
    case AVT_Sample3D:
    case AVT_Stream3D:
        return false;
    }
    return true;
}

bool AudioDriver::SetPan(int type, int index, float pan, bool unused) {
    if (index == -1) {
        return false;
    }
    float volume;
    switch (type) {
    case AVT_Sample:
        GetVolume(AVT_Sample, index, &volume);
        AIL_set_sample_volume_pan(GetSample(index), volume, pan);
        return true;
    case AVT_Stream:
        GetVolume(AVT_Stream, index, &volume);
#ifdef PIRATES_MODERN
        AIL_set_sample_volume_pan(AIL_stream_sample_handle(m_streams[index].handle), volume, pan);
#else
        AIL_set_stream_volume_pan(m_streams[index].handle, volume, pan);
#endif
        return true;
    case AVT_Sample3D:
    case AVT_Stream3D:
        return false;
    }
    return true;
}

bool AudioDriver::GetPosition(int type, int index, U32* position) {
    if (index == -1) {
        return false;
    }
    S32 milliseconds;
    switch (type) {
    case AVT_Sample:
        *position = AIL_sample_position(GetSample(index));
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        *position = AIL_sample_position(GetSample3D(index));
#else
        *position = AIL_3D_sample_offset(GetSample3D(index));
#endif
        return true;
    case AVT_Stream:
        AIL_stream_ms_position(m_streams[index].handle, NULL, &milliseconds);
        *position = milliseconds;
        return true;
    case AVT_Stream3D:
        AIL_stream_ms_position(m_streams3D[index].handle, NULL, &milliseconds);
        *position = milliseconds;
        return true;
    }
    return true;
}

bool AudioDriver::SetPosition(int type, int index, U32 position) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        AIL_set_sample_position(GetSample(index), position);
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        AIL_set_sample_position(GetSample3D(index), position);
#else
        AIL_set_3D_sample_offset(GetSample3D(index), position);
#endif
        return true;
    case AVT_Stream:
        AIL_set_stream_ms_position(m_streams[index].handle, position);
        return true;
    case AVT_Stream3D:
        AIL_set_stream_ms_position(m_streams3D[index].handle, position);
        return true;
    }
    return true;
}

bool AudioDriver::GetPosition3D(int type, int index, NiPoint3* position) {
    return true;
}

bool AudioDriver::SetPosition3D(int type, int index, NiPoint3 position) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample:
        SetSamplePosition3D(GetSample(index), position);
        return true;
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        // Giving it a position is what makes a Miles 9.x sample a 3D one.
        AIL_set_sample_3D_position(GetSample3D(index), position.x, position.y, 0.0f);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        // The loudness stays the position's (z 0); the height sets the direction a headphone back end renders it from.
        MilesSetSample3DHeight(GetSample3D(index), position.z);
#endif
#else
        AIL_set_3D_position(GetSample3D(index), position.x, position.y, 0.0f);
#endif
        return true;
    case AVT_Stream:
        SetStreamPosition3D(m_streams[index].handle, position);
        return false;
    case AVT_Stream3D:
        SetStreamPosition3D(m_streams3D[index].handle, position);
        return true;
    }
    return true;
}

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
bool AudioDriver::SetElevation3D(int type, int index, float degrees) {
    if (index == -1 || type != AVT_Sample3D) {
        return false;
    }
    MilesSetSample3DElevation(GetSample3D(index), degrees);
    return true;
}
#endif

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
// The Miles sample of a driver voice: a stream's is its own sample.
static HSAMPLE RoutedSample(AudioDriver* driver, int type, int index) {
    if (index == -1) {
        return NULL;
    }
    switch (type) {
    case AVT_Sample:
        return driver->GetSample(index);
    case AVT_Sample3D:
        return driver->GetSample3D(index);
    case AVT_Stream:
        return AIL_stream_sample_handle(driver->m_streams[index].handle);
    }
    return NULL;
}

bool AudioDriver::SetAmbience2D(int type, int index, bool bed) {
    HSAMPLE sample = RoutedSample(this, type, index);
    if (sample == NULL) {
        return false;
    }
    MilesSetSampleAmbience(sample, bed ? 1 : 0);
    return true;
}

bool AudioDriver::SetReverbSend(int type, int index, float send) {
    HSAMPLE sample = RoutedSample(this, type, index);
    if (sample == NULL) {
        return false;
    }
    MilesSetSampleReverb(sample, send);
    return true;
}

bool AudioDriver::SetDebugName(int type, int index, const char* name) {
    HSAMPLE sample = RoutedSample(this, type, index);
    if (sample == NULL || name == NULL) {
        return false;
    }
    MilesDebugSetSampleName(sample, name);
    return true;
}
#endif

bool AudioDriver::GetVelocity(int type, int index, NiPoint3* velocity) {
    return true;
}

bool AudioDriver::SetVelocity(int type, int index, NiPoint3 velocity) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample3D:
        SetSampleVelocity(GetSample3D(index), velocity);
        return true;
    case AVT_Stream3D:
        SetStreamVelocity(m_streams3D[index].handle, velocity);
        return true;
    case AVT_Sample:
    case AVT_Stream:
        return false;
    }
    return true;
}

bool AudioDriver::SetDistances(int type, int index, float minDistance, float maxDistance) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample3D:
#ifdef PIRATES_MODERN
        // 1: the reverb send fades with distance, Miles 9.x's default (the game never sets a room, so nothing is sent).
        AIL_set_sample_3D_distances(GetSample3D(index), maxDistance, minDistance, 1);
#else
        AIL_set_3D_sample_distances(GetSample3D(index), maxDistance, minDistance);
#endif
        return true;
    case AVT_Stream3D:
        // A stream's sample, as in the stream helpers above: no call in the modern build.
#ifndef PIRATES_MODERN
        AIL_set_3D_sample_distances((H3DSAMPLE)m_streams3D[index].handle->samp, maxDistance, minDistance);
#endif
        return true;
    case AVT_Sample:
    case AVT_Stream:
        return false;
    }
    return true;
}

bool AudioDriver::GetCone(int type, int index, int* innerAngle, int* outerAngle, float* outerVolume) {
    return true;
}

bool AudioDriver::SetCone(int type, int index, int innerAngle, int outerAngle, float outerVolume) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample3D:
        SetSampleCone(GetSample3D(index), innerAngle, outerAngle, outerVolume);
        return true;
    case AVT_Stream3D:
        SetStreamCone(m_streams3D[index].handle, innerAngle, outerAngle, outerVolume);
        return true;
    case AVT_Sample:
    case AVT_Stream:
        return false;
    }
    return true;
}

bool AudioDriver::GetDistances(int type, int index, float* minDistance, float* maxDistance) {
    return true;
}

bool AudioDriver::GetOrientation(int type, int index, NiPoint3* front, NiPoint3* up) {
    return true;
}

bool AudioDriver::SetOrientation(int type, int index, NiPoint3 front, NiPoint3 up) {
    if (index == -1) {
        return false;
    }
    switch (type) {
    case AVT_Sample3D:
        SetSampleOrientation(GetSample3D(index), front, up);
        return true;
    case AVT_Stream3D:
        SetStreamOrientation(m_streams3D[index].handle, front, up);
        return true;
    case AVT_Sample:
    case AVT_Stream:
        return false;
    }
    return true;
}

bool AudioDriver::CountVoices() {
    int streamCount = 0;
    int sampleCount = 0;
    int sample3DCount = 0;
    HSTREAM streams[MAX_DRIVER_STREAMS];
    char name[256];
    HSAMPLE samples[MAX_DRIVER_SAMPLES];
    MilesSample3D samples3D[MAX_DRIVER_SAMPLES];
    if (m_provider3D != NO_3D_PROVIDER) {
        for (; sample3DCount < MAX_DRIVER_SAMPLES; sample3DCount++) {
#ifdef PIRATES_MODERN
            // Miles 9.x: 3D voices come from the digital driver's one pool of HSAMPLEs, as with 6.6's default provider
            // (Miles Fast 2D), whose 3D samples each took an HSAMPLE of the primary digital driver. With the default
            // pool of 64 the counts come out as the original's with that provider: 32 3D, 22 2D, 10 streams.
            samples3D[sample3DCount] = AIL_allocate_sample_handle(m_digitalDriver);
#else
            samples3D[sample3DCount] = AIL_allocate_3D_sample_handle(m_provider3D);
#endif
            if (samples3D[sample3DCount] == NULL) {
                break;
            }
        }
    }
    if (m_digitalDriver != NULL) {
        for (; sampleCount < MAX_DRIVER_SAMPLES; sampleCount++) {
            samples[sampleCount] = AIL_allocate_sample_handle(m_digitalDriver);
            if (samples[sampleCount] == NULL) {
                break;
            }
        }
    }
    int total = sampleCount + sample3DCount;
    int i;
    for (i = 0; i < sampleCount; i++) {
        AIL_release_sample_handle(samples[i]);
    }
    for (i = 0; i < sample3DCount; i++) {
#ifdef PIRATES_MODERN
        AIL_release_sample_handle(samples3D[i]);
#else
        AIL_release_3D_sample_handle(samples3D[i]);
#endif
    }
    // How many streams one sound file opens as: the first sound define's.
    strcpy(name, g_audioSystem.GetSoundDefine(0)->filename);
    strcat(name, ".wav");
    const char* path = FindSoundFile(name);
    if (path == NULL) {
        strcpy(name, g_audioSystem.GetSoundDefine(0)->filename);
        strcat(name, ".mp3");
        path = FindSoundFile(name);
        if (path == NULL) {
            return false;
        }
    }
    strcpy(name, path);
    for (; streamCount < MAX_DRIVER_STREAMS; streamCount++) {
        streams[streamCount] = AIL_open_stream(m_digitalDriver, name, 0);
        if (streams[streamCount] == NULL) {
            break;
        }
    }
    for (i = 0; i < streamCount; i++) {
        AIL_close_stream(streams[i]);
    }
    total -= streamCount;
    m_streamCount = streamCount;
    int count3D = (int)(total * 0.6f);
    if (count3D > sample3DCount) {
        count3D = sample3DCount;
    }
    m_sampleCount = total - count3D;
    m_sample3DCount = count3D;
    return true;
}

bool AudioDriver::CreateSamples() {
    m_samples = new AudioVoice<HSAMPLE>[m_sampleCount];
    int i;
    for (i = 0; i < m_sampleCount; i++) {
        m_samples[i].handle = NULL;
        m_samples[i].free = true;
    }
    for (i = 0; i < m_sampleCount; i++) {
        m_samples[i].handle = AIL_allocate_sample_handle(m_digitalDriver);
        if (m_samples[i].handle == NULL) {
            return false;
        }
#ifdef PIRATES_MODERN
        // Miles 9.x's init takes a format. It does not matter which: setting the file re-initialises the sample in
        // the file's format. 16-bit mono is what 9.x's own AIL_set_sample_file initialises it with.
        AIL_init_sample(m_samples[i].handle, DIG_F_MONO_16);
#else
        AIL_init_sample(m_samples[i].handle);
#endif
        m_samples[i].free = true;
    }
    return true;
}

bool AudioDriver::FreeSamples() {
    for (int i = 0; i < m_sampleCount; i++) {
        AIL_release_sample_handle(m_samples[i].handle);
        m_samples[i].free = true;
    }
    delete[] m_samples;
    return true;
}

bool AudioDriver::Create3DSamples() {
    m_samples3D = new AudioVoice<MilesSample3D>[m_sample3DCount];
    int i;
    for (i = 0; i < m_sample3DCount; i++) {
        m_samples3D[i].handle = NULL;
        m_samples3D[i].free = true;
    }
    for (i = 0; i < m_sample3DCount; i++) {
#ifdef PIRATES_MODERN
        m_samples3D[i].handle = AIL_allocate_sample_handle(m_digitalDriver);
#else
        m_samples3D[i].handle = AIL_allocate_3D_sample_handle(m_provider3D);
#endif
        if (m_samples3D[i].handle == NULL) {
            return false;
        }
        m_samples3D[i].free = true;
    }
    return true;
}

bool AudioDriver::Free3DSamples() {
    for (int i = 0; i < m_sample3DCount; i++) {
#ifdef PIRATES_MODERN
        AIL_release_sample_handle(m_samples3D[i].handle);
#else
        AIL_release_3D_sample_handle(m_samples3D[i].handle);
#endif
        m_samples3D[i].free = true;
    }
    delete[] m_samples3D;
    return true;
}

bool AudioDriver::CreateStreams() {
    m_streams = new AudioVoice<HSTREAM>[m_streamCount];
    for (int i = 0; i < m_streamCount; i++) {
        m_streams[i].handle = NULL;
        m_streams[i].free = true;
    }
    return true;
}

bool AudioDriver::FreeStreams() {
#ifdef PIRATES_BUGFIX
    // Made with new[] (CreateStreams); the original frees it with scalar delete.
    delete[] m_streams;
#else
    delete m_streams;
#endif
    return true;
}

bool AudioDriver::Create3DStreams() {
    m_streams3D = new AudioVoice<HSTREAM>[m_stream3DCount];
    for (int i = 0; i < m_stream3DCount; i++) {
        m_streams3D[i].handle = NULL;
        m_streams3D[i].free = true;
    }
    return true;
}

bool AudioDriver::Free3DStreams() {
#ifdef PIRATES_BUGFIX
    delete[] m_streams3D;
#else
    delete m_streams3D;
#endif
    return true;
}

bool AudioDriver::CreateVoices(int type) {
    switch (type) {
    case AVT_Sample:
        return CreateSamples();
    case AVT_Sample3D:
        return Create3DSamples();
    case AVT_Stream:
        return CreateStreams();
    case AVT_Stream3D:
        return Create3DStreams();
    }
    return false;
}

bool AudioDriver::FreeVoices(int type) {
    switch (type) {
    case AVT_Sample:
        return FreeSamples();
    case AVT_Sample3D:
        return Free3DSamples();
    case AVT_Stream:
        return FreeStreams();
    case AVT_Stream3D:
        return Free3DStreams();
    }
    return false;
}

// A free sample must also have finished playing; Miles re-initialises it.
int AudioDriver::FindFreeSample() {
    for (int i = 0; i < m_sampleCount; i++) {
        if (m_samples[i].free && AIL_sample_status(m_samples[i].handle) == SMP_DONE) {
#ifdef PIRATES_MODERN
            AIL_init_sample(m_samples[i].handle, DIG_F_MONO_16);
#else
            AIL_init_sample(m_samples[i].handle);
#endif
            m_samples[i].free = false;
            return i;
        }
    }
    return -1;
}

int AudioDriver::FindFreeSample3D() {
    for (int i = 0; i < m_sample3DCount; i++) {
#ifdef PIRATES_MODERN
        if (m_samples3D[i].free && AIL_sample_status(m_samples3D[i].handle) == SMP_DONE) {
#else
        if (m_samples3D[i].free && AIL_3D_sample_status(m_samples3D[i].handle) == SMP_DONE) {
#endif
            m_samples3D[i].free = false;
            return i;
        }
    }
    return -1;
}

// A stream is marked in use only once Open has opened it.
int AudioDriver::FindFreeStream() {
    for (int i = 0; i < m_streamCount; i++) {
        if (m_streams[i].free) {
            return i;
        }
    }
    return -1;
}

void AudioDriver::CloseStream(int index) {
    if (index >= 0 && index < m_streamCount) {
        AIL_close_stream(m_streams[index].handle);
        m_streams[index].handle = NULL;
        m_streams[index].free = true;
    }
}

int AudioDriver::FindFreeStream3D() {
    for (int i = 0; i < m_stream3DCount; i++) {
        if (m_streams3D[i].free) {
            return i;
        }
    }
    return -1;
}

void AudioDriver::CloseStream3D(int index) {
    if (index >= 0 && index < m_stream3DCount) {
        AIL_close_stream(m_streams3D[index].handle);
        m_streams3D[index].handle = NULL;
        m_streams3D[index].free = true;
    }
}

int AudioDriver::AllocVoice(int type) {
    switch (type) {
    case AVT_Sample:
        return FindFreeSample();
    case AVT_Sample3D:
        return FindFreeSample3D();
    case AVT_Stream:
        return FindFreeStream();
    case AVT_Stream3D:
        return FindFreeStream3D();
    }
    return -1;
}

void AudioDriver::FreeVoice(int type, int index) {
    if (index == -1) {
        return;
    }
    switch (type) {
    case AVT_Sample:
        m_samples[index].free = true;
        break;
    case AVT_Sample3D:
        m_samples3D[index].free = true;
        break;
    case AVT_Stream:
        CloseStream(index);
        break;
    case AVT_Stream3D:
        CloseStream3D(index);
        break;
    }
}

void AILCALLBACK AudioDriver::MilesSampleEnd(HSAMPLE sample) {
    AudioDriver* driver = g_audioSystem.m_driver;
    for (int i = 0; i < driver->m_sampleCount; i++) {
        if (driver->m_samples[i].handle == sample) {
            driver->m_sampleEnd(i);
            return;
        }
    }
}

void AILCALLBACK AudioDriver::Miles3DSampleEnd(MilesSample3D sample) {
    AudioDriver* driver = g_audioSystem.m_driver;
    for (int i = 0; i < driver->m_sample3DCount; i++) {
        if (driver->m_samples3D[i].handle == sample) {
            driver->m_sample3DEnd(i);
            return;
        }
    }
}

void AILCALLBACK AudioDriver::MilesStreamEnd(HSTREAM stream) {
    AudioDriver* driver = g_audioSystem.m_driver;
    for (int i = 0; i < driver->m_streamCount; i++) {
        if (driver->m_streams[i].handle == stream) {
            driver->m_streamEnd(i);
            return;
        }
    }
}

void AILCALLBACK AudioDriver::Miles3DStreamEnd(HSTREAM stream) {
    AudioDriver* driver = g_audioSystem.m_driver;
    for (int i = 0; i < driver->m_stream3DCount; i++) {
        if (driver->m_streams3D[i].handle == stream) {
            driver->m_stream3DEnd(i);
            return;
        }
    }
}

#ifdef PIRATES_MODERN
void* AILCALLBACK AudioDriver::MilesAlloc(UINTa size) {
#else
void* AILCALLBACK AudioDriver::MilesAlloc(U32 size) {
#endif
    return g_audioSystem.m_driver->m_alloc(size);
}

void AILCALLBACK AudioDriver::MilesFree(void* block) {
    if (block != NULL) {
        g_audioSystem.m_driver->m_free(block);
    }
}

void AudioDriver::Reset() {
    m_unused30 = 0;
}

bool AudioDriverBase::Update(float elapsed) {
    return true;
}

#ifdef PIRATES_MODERN
// Miles 9.3 calls a stream's end callback only for a stream it preloaded whole. For one it streams from the file, the
// call is armed only when a read past the end completes, and no read past the end is ever issued (mssstrm.cpp: doread
// with nothing left starts no read, so load_buffer_into_Miles never sees the empty buffer that sets docallback). 6.6
// called it for both, and a sound whose end never came kept its stream slot: the cutscene stings leaked two of the
// ten per dance until the dance's music could not open. So the ends are polled, on the audio thread after the sounds'
// update: AIL_stream_status is SMP_DONE once all of it has played (SMP_STOPPED while paused or before the start).
static void ReportStreamEnds(AudioVoice<HSTREAM>* streams, int count, AudioEndCallback onEnd) {
    for (int i = 0; i < count; i++) {
        AudioVoice<HSTREAM>& stream = streams[i];
        if (!stream.free && !stream.endReported && stream.handle != NULL &&
            AIL_stream_status(stream.handle) == SMP_DONE) {
            stream.endReported = true;
            onEnd(i);
        }
    }
}

bool AudioDriver::Update(float elapsed) {
    if (m_streamEnd != NULL) {
        ReportStreamEnds(m_streams, m_streamCount, m_streamEnd);
    }
    if (m_stream3DEnd != NULL) {
        ReportStreamEnds(m_streams3D, m_stream3DCount, m_stream3DEnd);
    }
    return true;
}
#endif

bool AudioDriverBase::Init(int sampleRate, int bits, int channels, bool use3D) {
    m_sampleCount = 0;
    m_streamCount = 0;
    m_sample3DCount = 0;
    m_stream3DCount = 0;
    if (!CountVoices()) {
        return false;
    }
    if (!CreateSamples()) {
        return false;
    }
    if (!CreateStreams()) {
        return false;
    }
    if (use3D) {
        if (!Create3DSamples()) {
            return false;
        }
        if (!Create3DStreams()) {
            return false;
        }
    }
    return true;
}

bool AudioDriverBase::Shutdown(bool use3D) {
    bool ok = true;
    if (!FreeSamples() || !FreeStreams()) {
        ok = false;
    }
    if (use3D) {
        if (!Free3DSamples() || !Free3DStreams()) {
            return false;
        }
    }
    return ok;
}
