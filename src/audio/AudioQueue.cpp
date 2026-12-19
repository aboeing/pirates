#include "audio/AudioQueue.h"

#include <mmsystem.h>
#include <new>

#include "audio/AudioManager.h"
#include "audio/AudioSystem.h"
#include "audio/GoldMusic.h"
#include "audio/SharedSoundData.h"
#include "audio/Sound.h"
#include "core/Remarks.h"
#include "game/GameGlobals.h"

static const char* s_audioQueueRemarkGroup = "Sound";
// Registered when the program starts, as the original's static initialiser does (the id is not used).
static const char* s_audioQueueRemarkGroupId = RegisterRemarkGroup(s_audioQueueRemarkGroup);

// The queue's statistics, reported by Close.
static int s_maxQueueSize;
static int s_maxQueueDelay;   // ms from Post to the audio thread taking the command
static int s_maxThreadDelay;  // ms the audio thread came late for a round
static int s_totalThreadDelay;
static int s_delayHistogram[AUDIO_DELAY_BUCKETS];  // commands by delay, AUDIO_DELAY_BUCKET_MS each
static char s_percentBar[] =
    "****************************************************************************************************";

bool OutputAudioQueueRemarksF(int level, const char* format, ...) {
    if (!g_bOutputRemarks || (level != RL_Always && g_remarkLevels == 0)) {
        return false;
    }
    va_list args;
    va_start(args, format);
    return OutputRemarksVF(s_audioQueueRemarkGroup, level, format, args);
}

#ifdef PIRATES_MODERN
AudioQueue::AudioQueue() {
    InitializeCriticalSection(&m_lock);
    m_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    m_outstanding = 0;
}

AudioQueue::~AudioQueue() {
    Close();
    CloseHandle(m_wake);
    DeleteCriticalSection(&m_lock);
}

void AudioQueue::Reset() {
    EnterCriticalSection(&m_lock);
    m_outstanding -= (long)m_posted.size();
    m_posted.clear();
    LeaveCriticalSection(&m_lock);
}
#else
AudioQueue::AudioQueue() {
    m_write = 0;
    m_read = 0;
}

AudioQueue::~AudioQueue() {
    Close();
}
#endif

void AudioQueue::Close() {
#ifdef PIRATES_MODERN
    Reset();
#else
    m_write = 0;
    m_read = 0;
#endif
    if (!OutputAudioQueueRemarksF(RL_Info, "Audio Queue statistics")) {
        return;
    }
    OutputRemarkStringF("\tmax queue size: %d\n", s_maxQueueSize);
    OutputRemarkStringF("\tmax queue delay: %dms\n", s_maxQueueDelay);
    OutputRemarkStringF("\tmax thread delay: %dms\n", s_maxThreadDelay);
    OutputRemarkStringF("\ttotal thread delay: %dms\n", s_totalThreadDelay);
    int total = 0;
    for (int bucket = 0; bucket < AUDIO_DELAY_BUCKETS; bucket++) {
        total += s_delayHistogram[bucket];
    }
    if (total != 0 && OutputAudioQueueRemarksF(RL_Warning, NULL)) {
        int delay = 0;
        for (int bucket = 0; bucket < AUDIO_DELAY_BUCKETS; bucket++) {
            OutputRemarkStringF("\t>%3dms: %.*s\n", delay, (s_delayHistogram[bucket] * 100 + total - 1) / total,
                                s_percentBar);
            if (delay > s_maxQueueDelay) {
                break;
            }
            delay += AUDIO_DELAY_BUCKET_MS;
        }
    }
}

#ifdef PIRATES_MODERN
bool AudioQueue::Post(AudioCommand command) {
    if (!IsAudioAvailable()) {
        return false;
    }
    command.time = timeGetTime();
    EnterCriticalSection(&m_lock);
    m_posted.push_back(command);
    int waiting = (int)m_posted.size();
    InterlockedIncrement(&m_outstanding);
    LeaveCriticalSection(&m_lock);
    if (waiting > s_maxQueueSize) {
        s_maxQueueSize = waiting;
    }
    if (waiting == AUDIO_QUEUE_WAKE_AT) {
        SetEvent(m_wake);
    }
    return true;
}

void AudioQueue::Process() {
    static DWORD s_lastRound = timeGetTime();
    DWORD now = timeGetTime();
    // Woken early by Post, a round comes sooner than the period: not late.
    int late = (int)(now - s_lastRound) - AUDIO_THREAD_PERIOD_MS;
    s_lastRound = now;
    if (late > s_maxThreadDelay) {
        s_maxThreadDelay = late;
    }
    if (late > AUDIO_DELAY_BUCKET_MS) {
        s_totalThreadDelay += late;
    }
    EnterCriticalSection(&m_lock);
    m_taken.swap(m_posted);
    LeaveCriticalSection(&m_lock);
    for (size_t i = 0; i < m_taken.size(); i++) {
        int delay = timeGetTime() - m_taken[i].time;
        if (delay > s_maxQueueDelay) {
            s_maxQueueDelay = delay;
        }
        int bucket = delay / AUDIO_DELAY_BUCKET_MS;
        if (bucket > AUDIO_DELAY_BUCKETS - 1) {
            bucket = AUDIO_DELAY_BUCKETS - 1;
        }
        s_delayHistogram[bucket]++;
        ExecuteAudioCommand(m_taken[i]);
        InterlockedDecrement(&m_outstanding);
    }
    m_taken.clear();  // keeps its capacity for the next round
}
#else
bool AudioQueue::Post(AudioCommand command) {
    if (!IsAudioAvailable()) {
        return false;
    }
    int pending = Pending();
    if (pending > s_maxQueueSize) {
        s_maxQueueSize = pending;
    }
    if (pending > AUDIO_QUEUE_NEARLY_FULL) {
        while (Pending() != 0) {
            Sleep(1);
        }
    }
    command.time = timeGetTime();
    m_commands[m_write] = command;
    m_write = (m_write + 1) % AUDIO_QUEUE_SIZE;
    return true;
}

void AudioQueue::Process() {
    static DWORD s_lastRound = timeGetTime();
    DWORD now = timeGetTime();
    int late = now - s_lastRound - AUDIO_THREAD_PERIOD_MS;
    s_lastRound = now;
    if (late > s_maxThreadDelay) {
        s_maxThreadDelay = late;
    }
    if (late > AUDIO_DELAY_BUCKET_MS) {
        s_totalThreadDelay += late;
    }
    while (m_read != m_write) {
        int delay = timeGetTime() - m_commands[m_read].time;
        if (delay > s_maxQueueDelay) {
            s_maxQueueDelay = delay;
        }
        int bucket = delay / AUDIO_DELAY_BUCKET_MS;
        if (bucket > AUDIO_DELAY_BUCKETS - 1) {
            bucket = AUDIO_DELAY_BUCKETS - 1;
        }
        s_delayHistogram[bucket]++;
        ExecuteAudioCommand(m_commands[m_read]);
        m_read = (m_read + 1) % AUDIO_QUEUE_SIZE;
    }
}
#endif

// The queued resume: plays the sound again; markStart sets the music start time.
static __forceinline void ResumeQueuedSound(Sound** handle, bool markStart) {
    if (handle != NULL && *handle != NULL) {
        (*handle)->Play();
    }
    if (markStart) {
        g_audioManager.m_musicStartTime = (int)(g_currentScaledInputLogTimeSecs * 1000.0f);
    }
}

void ExecuteAudioCommand(const AudioCommand& command) {
    switch (command.type) {
    case AC_AttachListener:
        g_audioManager.AttachListener(false, static_cast<NiAVObject*>(command.objects[0]));
        break;
    case AC_SetListenerPosition: {
        NiPoint3 position = command.points[0];
        GetAudioSystem().GetListener()->SetPosition(position);
        break;
    }
    case AC_SetListenerTransform:
        g_audioManager.SetListenerTransform(false, command.points[0], command.points[1]);
        break;
    case AC_SetDopplerFactor:
        GetAudioSystem().SetDopplerFactor(command.values[0]);
        break;
    case AC_SetDistanceFactor:
        GetAudioSystem().SetDistanceFactor(command.values[0]);
        break;
    case AC_PushScene:
        g_audioManager.PushScene(command.args[0]);
        break;
    case AC_PopScene:
        g_audioManager.PopScene(command.args[0]);
        break;
    case AC_PlaySoundByName:
        g_audioManager.PlaySoundByName(false, command.text.m_chars, command.points[0]);
        break;
    case AC_PlaySound2D:
        g_audioManager.PlaySound2D(false, command.args[0], command.args[1], command.args[2], command.args[3],
                                   command.args[4], static_cast<Sound2D**>(command.objects[0]), command.values[0]);
        break;
    case AC_PlayStreamed2D:
        g_audioManager.PlayStreamed2D(false, command.args[0], command.args[1], command.args[2], command.args[3],
                                      command.args[4], static_cast<Sound2D**>(command.objects[0]),
                                      command.values[0]);
        break;
    case AC_PlayOrResume2D:
        g_audioManager.PlayOrResume2D(false, command.args[0], command.args[1], command.args[2], command.args[3],
                                      command.args[4], static_cast<Sound2D**>(command.objects[0]),
                                      command.values[0]);
        break;
    case AC_PlaySoundFile2D: {
        Sound2D** handle = static_cast<Sound2D**>(command.objects[0]);
        Sound2D* sound = g_audioSystem.PlaySoundFile2D(command.text.m_chars, command.args[0] * 0.01f,
                                                       (command.args[1] + 100.0f) * 0.005f, command.args[2], false);
        if (handle != NULL) {
            *handle = sound;
        }
        break;
    }
    case AC_PlaySound3D:
        g_audioManager.PlaySound3D(false, command.args[0], static_cast<NiAVObject*>(command.objects[0]),
                                   command.points[0], command.args[1], command.args[2], command.args[3],
                                   command.args[4], command.args[5], static_cast<Sound3D**>(command.objects[1]),
                                   command.values[0]);
        break;
    case AC_PlayOrResume3D:
        g_audioManager.PlayOrResume3D(false, command.args[0], static_cast<NiAVObject*>(command.objects[1]),
                                      command.points[0], command.args[1], command.args[2], command.args[3],
                                      command.args[4], command.args[5], static_cast<Sound3D**>(command.objects[0]),
                                      command.values[0]);
        break;
    case AC_PlaySoundFile3D:
        g_audioManager.PlaySoundFile3D(false, command.text.m_chars, command.points[0], command.args[0],
                                       command.args[1], command.args[2], command.args[3],
                                       static_cast<NiAVObject*>(command.objects[0]), command.args[4],
                                       static_cast<Sound3D**>(command.objects[1]));
        break;
    case AC_PlayMusic:
#if defined(PIRATES_MODERN)
        GoldMusicLogPlay("AC_PlayMusic", command.args[0], PercentToVolume(command.args[2]), command.args[6],
                         command.args[5] != 0, command.values[0]);
#endif
        g_audioManager.PlayMusic(false, command.args[0], command.args[2], command.args[3], command.args[4],
                                 command.args[5] != 0, command.values[0], command.args[1] != 0,
                                 static_cast<Sound2D**>(command.objects[0]), command.args[6]);
        break;
    case AC_StartMusicTrack:
        g_audioManager.StartMusicTrack(false, command.args[0], command.args[2],
                                       static_cast<Sound2D**>(command.objects[0]), command.args[1]);
        break;
    case AC_QueueMusicTrack:
        g_audioManager.QueueMusicTrack(false, command.args[0], command.args[2],
                                       static_cast<Sound2D**>(command.objects[0]), command.args[1]);
        break;
    case AC_PlayMusicIfIdle:
        g_audioManager.PlayMusicIfIdle(false, command.args[0], command.args[2], command.args[3], command.args[4],
                                       command.args[5] != 0, command.values[0], command.args[1] != 0,
                                       static_cast<Sound2D**>(command.objects[0]), command.args[6]);
        break;
    case AC_StopMusic:
        g_audioManager.StopMusic(false, command.args[0], command.values[0]);
        break;
    case AC_StopAllMusic: {
        float fadeTime = command.values[0];
#if defined(PIRATES_MODERN)
        GoldMusicLog("music-stopall", "via=AC_StopAllMusic fade=%.2f", fadeTime);
#endif
        if (CheckAudioSystem()) {
            g_audioSystem.m_music.Stop(fadeTime);
        }
        break;
    }
    case AC_SetMusicTaperVolume:
        g_audioSystem.m_music.m_taperVolume = command.values[0];
        break;
    case AC_SetMusicCues:
#if defined(PIRATES_MODERN)
        GoldMusicLog("music-cues", "via=AC_SetMusicCues count=%d table=%p", command.args[0], command.objects[0]);
#endif
        g_audioSystem.m_music.m_cues = static_cast<MusicCue*>(command.objects[0]);
        g_audioSystem.m_music.m_cueCount = command.args[0];
        break;
    case AC_ClearMusicCues:
#if defined(PIRATES_MODERN)
        GoldMusicLog("music-cues", "via=AC_ClearMusicCues count=0 was=%d", g_audioSystem.m_music.m_cueCount);
#endif
        g_audioSystem.m_music.m_cues = NULL;
        g_audioSystem.m_music.m_cueCount = 0;
        break;
    case AC_StopSound3D:
        g_audioManager.StopSound3D(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                   command.values[0]);
        break;
    case AC_StopSound2D:
        g_audioManager.StopSound2D(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                   command.values[0]);
        break;
    case AC_PauseSound: {
        Sound** handle = static_cast<Sound**>(command.objects[0]);
        if (handle != NULL && *handle != NULL) {
            (*handle)->Pause();
        }
        break;
    }
    case AC_ResumeSound:
        ResumeQueuedSound(static_cast<Sound**>(command.objects[0]), command.args[0] != 0);
        break;
    case AC_ResumeSoundB:
        ResumeQueuedSound(static_cast<Sound**>(command.objects[0]), command.args[0] != 0);
        break;
    case AC_ForgetSound2D:
    case AC_ForgetSound3D: {
        Sound** handle = static_cast<Sound**>(command.objects[0]);
        if (handle != NULL && *handle != NULL) {
            *handle = NULL;
        }
        break;
    }
    case AC_ReleaseSound2D: {
        Sound** handle = static_cast<Sound**>(command.objects[0]);
#if defined(PIRATES_MODERN)
        // Not a StopSound2D, but it ends the same sound; the title code releases the music channel this way.
        if (GoldMusicHandleName(handle) != NULL) {
            GoldMusicLog("stop2d", "via=AC_ReleaseSound2D which=%s sound=%p", GoldMusicHandleName(handle),
                         handle != NULL ? (void*)*handle : NULL);
        }
#endif
        if (handle != NULL && *handle != NULL) {
            (*handle)->Stop(true);
            *handle = NULL;
        }
        break;
    }
    case AC_ReleaseSound3D: {
        Sound** handle = static_cast<Sound**>(command.objects[0]);
        if (handle != NULL && *handle != NULL) {
            (*handle)->Stop(true);
            *handle = NULL;
        }
        break;
    }
    case AC_PlaySoundGroup: {
        SoundGroup** group = static_cast<SoundGroup**>(command.objects[0]);
        *group = g_audioSystem.PlaySoundGroup(command.args[0], PercentToVolume(command.args[1]), command.values[0]);
        break;
    }
    case AC_StopSoundGroup:
        g_audioManager.StopSoundGroup(false, static_cast<SoundGroup**>(command.objects[0]), command.values[0]);
        break;
    case AC_SetMusicVolume:
        g_audioManager.SetMusicVolume(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                      command.args[1]);
        break;
    case AC_SetSound3DPosition:
        g_audioManager.SetSound3DPosition(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                          command.points[0]);
        break;
    case AC_FadeOutSound2D:
        g_audioManager.FadeOutSound2D(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                      command.values[0]);
        break;
    case AC_FadeOutSound3D:
        g_audioManager.FadeOutSound3D(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                      command.values[0]);
        break;
    case AC_SetSound2DVolume:
        g_audioManager.SetSound2DVolume(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                        command.values[0]);
        break;
    case AC_SetSound2DVolumeScale:
        g_audioManager.SetSound2DVolumeScale(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                       command.values[0]);
        break;
    case AC_SetSound3DVolume:
        g_audioManager.SetSound3DVolume(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                        command.values[0]);
        break;
    case AC_SetSound3DVolumeScale:
        g_audioManager.SetSound3DVolumeScale(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                       command.values[0]);
        break;
    case AC_SetSoundGroupVolume:
        g_audioManager.SetSoundGroupVolume(false, static_cast<SoundGroup**>(command.objects[0]), command.args[0]);
        break;
    case AC_SetSound2DPitchShift:
        g_audioManager.SetSound2DPitchShift(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                   command.args[1]);
        break;
    case AC_SetSound2DPitchShiftAndScale:
        g_audioManager.SetSound2DPitchShiftAndScale(false, command.args[0], static_cast<Sound2D**>(command.objects[0]),
                                            command.args[1], command.values[0]);
        break;
    case AC_SetSound3DPitchShift:
        g_audioManager.SetSound3DPitchShift(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                   command.args[1]);
        break;
    case AC_SetSound3DPitchShiftAndScale:
        g_audioManager.SetSound3DPitchShiftAndScale(false, command.args[0], static_cast<Sound3D**>(command.objects[0]),
                                            command.args[1], command.values[0]);
        break;
    case AC_Pause:
        g_audioManager.Pause(false, command.args[0] != 0);
        break;
    case AC_Resume:
        g_audioManager.Resume(false);
        break;
    }
}
