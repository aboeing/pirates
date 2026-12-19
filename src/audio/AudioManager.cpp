#include "audio/AudioManager.h"

#include <new>

#include "audio/AudioControl.h"
#include "audio/AudioDefines.h"
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
#include <miles_ext.h>

#include "audio/AudioDriver.h"
#endif
#include "audio/GoldMusic.h"
#include "audio/SharedSoundData.h"
#include "core/AssetIndex.h"
#include "platform/WinMain.h"

// Whether a sound is the given 2D / 3D script's; any script for -1.
static __forceinline bool PlaysScript2D(Sound2D* sound, int script) {
    if (script != -1) {
        if (sound->GetScript2D() == NULL || script != sound->GetScript2D()->id) {
            return false;
        }
    }
    return true;
}

static __forceinline bool PlaysScript3D(Sound3D* sound, int script) {
    if (script != -1) {
        if (sound->GetScript3D() == NULL || script != sound->GetScript3D()->id) {
            return false;
        }
    }
    return true;
}

void AudioThread::Run() {
    while (!m_stopRequested) {
        if (g_audioManager.m_musicStarted) {
            g_audioManager.m_musicStarted = false;
            g_audioManager.m_unused274D = false;
        }
        g_audioManager.m_contextMutex.Lock();
        g_audioManager.m_queue.Process();
        GetAudioSystem().Update();
        ReleaseMutex(g_audioManager.m_contextMutex.m_handle);
        Thread* current = Thread::Current();
#ifdef PIRATES_MODERN
        // Woken early when the game has queued enough (AudioQueue::Post), else every period.
        if (current != NULL && current->m_state != TS_Created && current->m_state != TS_Exiting) {
            HANDLE events[2] = {current->m_stopEvent, g_audioManager.m_queue.m_wake};
            if (WaitForMultipleObjects(2, events, FALSE, AUDIO_THREAD_PERIOD_MS) == WAIT_OBJECT_0) {
                current->ExitIfCurrent();
            }
        } else {
            WaitForSingleObject(g_audioManager.m_queue.m_wake, AUDIO_THREAD_PERIOD_MS);
        }
#else
        if (current != NULL && current->m_state != TS_Created && current->m_state != TS_Exiting) {
            if (WaitForSingleObject(current->m_stopEvent, AUDIO_THREAD_PERIOD_MS) == WAIT_OBJECT_0) {
                current->ExitIfCurrent();
            }
        } else {
            SleepEx(AUDIO_THREAD_PERIOD_MS, FALSE);
        }
#endif
    }
}

static void ReleaseContextVector(std::vector<int>& contexts) {
    std::vector<int>().swap(contexts);
}

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
// The reverb of the headphone audio (macOS) per scene: the room of the spatial back end's reverb and how much of what
// the scene's sounds send reaches it (a sound's own send is in Sound.cpp and Sound3D.cpp, and the level it sends at is
// that times this amount). A scene not here has no room (the open sea, ship battles, ramparts, land battles, decks).
// The room is the top of the scene stack's, never the loaded sound contexts'.
struct SceneReverb {
    int scene;  // eAudioScene
    int room;   // MilesRoom
    float amount;
};

static const SceneReverb s_sceneReverbs[] = {
    {AS_Town, MILES_ROOM_MediumChamber, 0.10f},      // the town sneak
    {AS_DuelPool0, MILES_ROOM_MediumChamber, 0.15f},  // the courtyard
    {AS_DuelPool1, MILES_ROOM_MediumChamber, 0.15f},  // the fountain
    {AS_DuelTavern, MILES_ROOM_MediumRoom, 0.25f},
    {AS_Dance, MILES_ROOM_MediumHall, 0.15f},
    {AS_Carib, MILES_ROOM_LargeRoom, 0.05f},
    {AS_Mansion, MILES_ROOM_MediumHall, 0.15f},
    {AS_Tavern, MILES_ROOM_MediumRoom, 0.25f},
    {AS_Opening, MILES_ROOM_MediumRoom, 0.25f},
};

static void ApplySceneReverb(const std::vector<int>& scenes) {
    int room = -1;
    float amount = 0.0f;
    if (g_headphoneAudio != HEADPHONE_AUDIO_Off && !scenes.empty()) {
        for (const SceneReverb& row : s_sceneReverbs) {
            if (row.scene == scenes.back()) {
                room = row.room;
                amount = row.amount;
                break;
            }
        }
    }
    MilesSetHeadphoneRoom(room, amount);
}
#endif

// The sound handles the game keeps for the whole session; Init forgets them, Shutdown stops them.
static __forceinline void PostSessionSoundCommand(AudioQueue& queue, int type, Sound2D** handle) {
    AudioCommand command;
    command.type = type;
    command.objects[0] = handle;
    queue.Post(command);
}

AudioManager::AudioManager() {
    m_cues.count = 0;
    m_cues.points = NULL;
    m_3dDriverName = "";
    m_thread = NULL;
    m_pauseCount = 0;
    m_musicStartTime = -1;
}

AudioManager::~AudioManager() {
    m_cues.Free();
}

bool AudioManager::Init() {
    ReleaseContextVector(m_loadedContexts);
    ReleaseContextVector(m_scenes);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    ApplySceneReverb(m_scenes);
#endif
    m_paused = false;
    m_unused274D = false;
    m_musicStarted = false;
    m_queueDisabled = false;
    m_cues.Free();
    m_pauseCount = 0;
    m_musicStartTime = -1;
    SetAudio3DDriver(g_audio3DDriverName);
    LoadAudioDefines();
    LoadAudio2DScripts();
    LoadAudio3DScripts();
    LoadSoundScapes();
    if (!InitAudioSystem(true)) {
        g_audioSystem.FreeNameLists(false);
        return false;
    }
    g_audioSystem.FreeNameLists(false);
    LoadSoundContext(SC_Generic, -2);
#ifdef PIRATES_MODERN
    m_queue.Reset();
#else
    m_queue.m_write = 0;
    m_queue.m_read = 0;
#endif
    m_thread = new AudioThread;
    SetThreadPriority(m_thread->m_handle, THREAD_PRIORITY_HIGHEST);
    m_thread->Start(NULL);
    PostSessionSoundCommand(m_queue, AC_ForgetSound2D, &g_menuHighlightSound);
    PostSessionSoundCommand(m_queue, AC_ForgetSound2D, &g_menuRefusedSound);
    PostSessionSoundCommand(m_queue, AC_ForgetSound2D, &g_menuSelectSound);
    PostSessionSoundCommand(m_queue, AC_ForgetSound2D, &g_musicSound);
    PostSessionSoundCommand(m_queue, AC_ForgetSound2D, &g_music2Sound);
    PostSessionSoundCommand(m_queue, AC_ForgetSound2D, &g_menuMusicSound);
    g_bMusicPlaying = false;
    g_bMusic2Playing = false;
    g_bOutOfPrison = false;
    g_bLeavePortMusicArmed = true;
    g_bHunterGoneCuePending = false;
    ApplyVolumeSettings();
    return true;
}

void AudioManager::Shutdown() {
    PostSessionSoundCommand(m_queue, AC_ReleaseSound2D, &g_menuHighlightSound);
    PostSessionSoundCommand(m_queue, AC_ReleaseSound2D, &g_menuRefusedSound);
    PostSessionSoundCommand(m_queue, AC_ReleaseSound2D, &g_menuSelectSound);
    PostSessionSoundCommand(m_queue, AC_ReleaseSound2D, &g_musicSound);
    PostSessionSoundCommand(m_queue, AC_ReleaseSound2D, &g_music2Sound);
    PostSessionSoundCommand(m_queue, AC_ReleaseSound2D, &g_menuMusicSound);
    g_bMusicPlaying = false;
    g_bMusic2Playing = false;
    g_bLeavePortMusicArmed = true;
    g_bHunterGoneCuePending = false;
    while (m_queue.Pending() != 0) {
        Sleep(1);
    }
    if (m_thread != NULL) {
        delete m_thread;
        m_thread = NULL;
    }
    m_queue.Close();
    UnloadSoundContexts(0, NULL);
    GetAudioSystem().Shutdown();
}

void AudioManager::Set3DAudioDriver(String name) {
    m_3dDriverName = name;
}

float GetMovieVolume() {
    if (!GetAudioSystem().IsInitialised()) {
        return 0.0f;
    }
    return g_audioSystem.GetChannel(VC_Sound)->m_volume * g_audioSystem.GetChannel(VC_Master)->m_volume;
}

bool AudioManager::InitAudioSystem(bool use3D) {
    AudioSettings settings;
    settings.m_use3D = use3D;
    settings.m_3dDriverName = m_3dDriverName;
    settings.m_cacheLimit = 0;
    return GetAudioSystem().Init(&settings);
}

void AudioManager::AttachListener(bool queued, NiAVObjectPtr spNode) {
    if (queued) {
        AudioCommand command;
        command.type = AC_AttachListener;
        command.objects[0] = spNode;
        m_queue.Post(command);
    } else {
        NiAVObjectPtr spListenerNode = spNode;
        if (GetAudioSystem().GetListener() != NULL) {
            GetAudioSystem().GetListener()->SetNode(spListenerNode);
        }
    }
}

void AudioManager::SetListenerTransform(bool queued, NiPoint3 position, NiPoint3 direction) {
    if (queued) {
        AudioCommand command;
        command.points[0] = position;
        command.points[1] = direction;
        command.type = AC_SetListenerTransform;
        m_queue.Post(command);
    } else {
        GetAudioSystem().GetListener()->SetTransform(position, direction);
    }
}

void AudioManager::PushScene(int scene) {
    if (!IsAudioAvailable()) {
        return;
    }
    while (m_queue.Pending() != 0) {
        Sleep(AUDIO_QUEUE_POLL_MS);
    }
    m_scenes.push_back(scene);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    ApplySceneReverb(m_scenes);
#endif
    int context = GetSceneSoundContext(scene);
    if (context != -1) {
        g_audioManager.UnloadSoundContexts(g_audioSystem.m_contextMasks[SC_Generic], NULL);
        g_audioManager.LoadSoundContext(context, -2);
        if (scene >= AS_DuelDeck0 && scene <= AS_DuelRampart && g_duelOpponentSounds != -1) {
            g_audioManager.LoadSoundContext(SC_DuelCapt1 + g_duelOpponentSounds, -2);
        }
    }
}

void AudioManager::PopScene(int scene) {
    if (!IsAudioAvailable()) {
        return;
    }
    while (m_queue.Pending() != 0) {
        Sleep(AUDIO_QUEUE_POLL_MS);
    }
    if (!m_scenes.empty()) {
        m_scenes.pop_back();
    }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    ApplySceneReverb(m_scenes);
#endif
    if (GetSceneSoundContext(scene) != -1) {
        g_audioManager.UnloadSoundContexts(g_audioSystem.m_contextMasks[SC_Generic], NULL);
#ifdef PIRATES_BUGFIX
        // Popping the last scene leaves the stack empty, and back() reads before its start.
        if (!m_scenes.empty()) {
            g_audioManager.LoadSoundContext(GetSceneSoundContext(m_scenes.back()), -2);
        }
#else
        g_audioManager.LoadSoundContext(GetSceneSoundContext(m_scenes.back()), -2);
#endif
    }
}

bool AudioManager::LoadSoundContext(int context, int variant) {
    m_contextMutex.Lock();
    if (context == -1) {
        ReleaseMutex(m_contextMutex.m_handle);
        return false;
    }
    if (!g_audioSystem.LoadContext(context, variant)) {
        ReleaseMutex(m_contextMutex.m_handle);
        return false;
    }
    m_loadedContexts.push_back(context);
    ReleaseMutex(m_contextMutex.m_handle);
    return true;
}

bool AudioManager::UnloadSoundContexts(int keepMask, const int* keepContexts) {
    m_contextMutex.Lock();
    if (!g_audioSystem.UnloadContexts(keepMask)) {
        ReleaseMutex(m_contextMutex.m_handle);
        return false;
    }
    if (keepContexts == NULL) {
        ReleaseContextVector(m_loadedContexts);
    } else {
        std::vector<int>::iterator it = m_loadedContexts.begin();
        while (it != m_loadedContexts.end()) {
            const int* keep;
            for (keep = keepContexts; *keep != -1; keep++) {
                if (*it == *keep) {
                    break;
                }
            }
            if (*keep != -1) {
                ++it;
            } else {
                m_loadedContexts.erase(it);
                it = m_loadedContexts.begin();
            }
        }
    }
    ReleaseMutex(m_contextMutex.m_handle);
    return true;
}

void AudioManager::PlaySound2D(bool queued, int script, int volume, int pan, int pitch, int variant, Sound2D** handle,
                               float fadeIn) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.type = AC_PlaySound2D;
            command.args[0] = script;
            command.args[1] = volume;
            command.args[2] = pan;
            command.args[3] = pitch;
            command.args[4] = variant;
            command.objects[0] = handle;
            command.values[0] = fadeIn;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    float soundVolume = PercentToVolume(volume);
    float soundPan = PercentToPan(pan);
    Sound2D* sound = g_audioSystem.PlayScript2D(script, false, false, soundVolume, soundPan, pitch, variant, false);
    if (sound != NULL && handle != NULL) {
        *handle = sound;
        if (fadeIn > 0.0f) {
            sound->FadeIn(fadeIn, -1.0f, 0.0f, -1.0f);
        }
    }
}

void AudioManager::PlayStreamed2D(bool queued, int script, int volume, int pan, int pitch, int variant,
                                  Sound2D** handle, float fadeIn) {
    if (m_queueDisabled && queued) {
        return;
    }
    g_audioSystem.m_startPosition = -1;
    if (queued) {
        AudioCommand command;
        command.type = AC_PlayStreamed2D;
        command.args[0] = script;
        command.args[1] = volume;
        command.args[2] = pan;
        command.args[3] = pitch;
        command.args[4] = variant;
        command.objects[0] = handle;
        command.values[0] = fadeIn;
        m_queue.Post(command);
        return;
    }
    float soundVolume = PercentToVolume(volume);
    float soundPan = PercentToPan(pan);
    Sound2D* sound = g_audioSystem.PlayScript2D(script, true, false, soundVolume, soundPan, pitch, variant, true);
    if (sound == NULL || handle == NULL) {
        g_audioSystem.m_startPosition = -2;
    } else {
        *handle = sound;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        // The streamed 2D sound is the scene music's channel (PrepareMusic): the narration, a leader's speech, the
        // stingers and the jail's bed come this way, and the headphone audio leaves all of it on the stereo bypass, dry.
        sound->SetHeadphoneDry();
#endif
        if (fadeIn > 0.0f) {
            sound->FadeIn(fadeIn, -1.0f, 0.0f, -1.0f);
        }
    }
}

void AudioManager::PlayOrResume2D(bool queued, int script, int volume, int pan, int pitch, int variant,
                                  Sound2D** handle, float fadeIn) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.type = AC_PlayOrResume2D;
            command.args[0] = script;
            command.args[1] = volume;
            command.args[2] = pan;
            command.args[3] = pitch;
            command.args[4] = variant;
            command.objects[0] = handle;
            command.values[0] = fadeIn;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    if (script < 0 || script >= SCRIPT2D_COUNT) {
        return;
    }
    int soundId = g_audioSystem.m_scripts2D[script].soundId;
    bool same = handle != NULL && *handle != NULL && (*handle)->GetSoundId() == soundId;
    if (handle != NULL && *handle != NULL) {
        if ((*handle)->IsPlaying() && same) {
            return;
        }
        if (*handle != NULL && (*handle)->IsPaused() && same) {
            (*handle)->Play();
            return;
        }
    }
    PlaySound2D(false, script, volume, pan, pitch, variant, handle, fadeIn);
}

void AudioManager::StopSound2D(bool queued, int script, Sound2D** handle, float fadeTime) {
    if (queued) {
        AudioCommand command;
        command.type = AC_StopSound2D;
        command.values[0] = fadeTime;
        command.objects[0] = handle;
        command.args[0] = script;
        m_queue.Post(command);
        return;
    }
#if defined(PIRATES_MODERN)
    if (GoldMusicHandleName(handle) != NULL) {
        GoldMusicLog("stop2d", "via=AudioManager::StopSound2D which=%s script=%d fade=%.2f sound=%p matched=%d",
                     GoldMusicHandleName(handle), script, fadeTime, (void*)*handle,
                     (*handle != NULL && PlaysScript2D(*handle, script)) ? 1 : 0);
    }
#endif
    if (handle != NULL && *handle != NULL && PlaysScript2D(*handle, script)) {
        if (fadeTime > 0.0f) {
            (*handle)->FadeOut(fadeTime, -1.0f, 0.0f, -1.0f);
            *handle = NULL;
        } else {
            (*handle)->Stop(true);
            *handle = NULL;
        }
    }
}

void AudioManager::FadeOutSound2D(bool queued, int script, Sound2D** handle, float time) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.type = AC_FadeOutSound2D;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = time;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript2D(*handle, script)) {
        (*handle)->FadeOut(time, -1.0f, 0.0f, -1.0f);
    }
}

void AudioManager::SetSound3DVolumeScale(bool queued, int script, Sound3D** handle, float scale) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.type = AC_SetSound3DVolumeScale;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = scale;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript3D(*handle, script)) {
        (*handle)->SetVolumeScale(scale);
    }
}

void AudioManager::SetSound2DVolume(bool queued, int script, Sound2D** handle, float volume) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.type = AC_SetSound2DVolume;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = volume;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript2D(*handle, script)) {
        (*handle)->SetVolume(volume, false);
    }
}

void AudioManager::SetSound2DVolumeScale(bool queued, int script, Sound2D** handle, float scale) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.type = AC_SetSound2DVolumeScale;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = scale;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript2D(*handle, script)) {
        (*handle)->SetVolumeScale(scale);
    }
}

void AudioManager::SetSound2DPitchShift(bool queued, int script, Sound2D** handle, int pitch) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.args[1] = pitch;
        command.type = AC_SetSound2DPitchShift;
        command.objects[0] = handle;
        command.args[0] = script;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript2D(*handle, script)) {
        (*handle)->AddFlags(SPF_Pitch);
        (*handle)->SetPitch(pitch);
    }
}

void AudioManager::SetSound2DPitchShiftAndScale(bool queued, int script, Sound2D** handle, int pitch,
                                                float volumeScale) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.args[1] = pitch;
        command.type = AC_SetSound2DPitchShiftAndScale;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = volumeScale;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript2D(*handle, script)) {
        (*handle)->AddFlags(SPF_Pitch);
        (*handle)->SetVolumeScale(volumeScale);
        (*handle)->SetPitch(pitch);
    }
}

void AudioManager::PlaySound3D(bool queued, int script, NiAVObjectPtr spNode, NiPoint3 position, int volume,
                               int pitch, int minDistance, int maxDistance, int variant, Sound3D** handle,
                               float fadeIn) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.args[2] = pitch;
            command.args[5] = variant;
            command.args[3] = minDistance;
            command.args[1] = volume;
            command.objects[1] = handle;
            command.points[0] = position;
            command.type = AC_PlaySound3D;
            command.args[0] = script;
            command.args[4] = maxDistance;
            command.objects[0] = spNode;
            command.values[0] = fadeIn;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    float soundVolume = PercentToVolume(volume);
    float soundMaxDistance = maxDistance == -1 ? -1.0f : (float)maxDistance;
    float soundMinDistance = minDistance == -1 ? -1.0f : (float)minDistance;
    Sound3D* sound = g_audioSystem.PlayScript3D(script, false, spNode, position, soundVolume, pitch, soundMinDistance,
                                                soundMaxDistance, variant);
    if (sound != NULL && handle != NULL) {
        *handle = sound;
        if (fadeIn > 0.0f) {
            sound->FadeIn(fadeIn, -1.0f, 0.0f, -1.0f);
        }
    }
}

void AudioManager::PlayOrResume3D(bool queued, int script, NiAVObjectPtr spNode, NiPoint3 position, int volume,
                                  int pitch, int minDistance, int maxDistance, int variant, Sound3D** handle,
                                  float fadeIn) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.args[1] = volume;
            command.args[2] = pitch;
            command.args[3] = minDistance;
            command.args[4] = maxDistance;
            command.objects[0] = handle;
            command.points[0] = position;
            command.args[5] = variant;
            command.type = AC_PlayOrResume3D;
            command.args[0] = script;
            command.objects[1] = spNode;
            command.values[0] = fadeIn;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    if (script < 0 || script >= SCRIPT3D_COUNT) {
        return;
    }
    int soundId = g_audioSystem.m_scripts3D[script].soundId;
    bool same = handle != NULL && *handle != NULL && (*handle)->GetSoundId() == soundId;
    if (handle != NULL && *handle != NULL && (*handle)->IsPlaying() && same) {
        return;
    }
    PlaySound3D(false, script, spNode, position, volume, pitch, minDistance, maxDistance, variant, handle, fadeIn);
}

void AudioManager::PlaySoundFile3D(bool queued, const char* name, NiPoint3 position, int volume, int pitch,
                                   int minDistance, int maxDistance, NiAVObjectPtr spNode, int unused,
                                   Sound3D** handle) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.args[0] = volume;
            command.args[1] = pitch;
            command.type = AC_PlaySoundFile3D;
            command.args[2] = minDistance;
            command.args[3] = maxDistance;
            command.args[4] = unused;
            command.text = name;
            command.points[0] = position;
            command.objects[0] = spNode;
            command.objects[1] = handle;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    Sound3D* sound = g_audioSystem.PlaySoundFile3D(name, position, volume * 0.01f, pitch, (float)minDistance,
                                                   (float)maxDistance, spNode);
    if (handle != NULL) {
        *handle = sound;
    }
}

void AudioManager::StopSound3D(bool queued, int script, Sound3D** handle, float fadeTime) {
    if (queued) {
        AudioCommand command;
        command.type = AC_StopSound3D;
        command.values[0] = fadeTime;
        command.objects[0] = handle;
        command.args[0] = script;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript3D(*handle, script)) {
        if (fadeTime > 0.0f) {
            (*handle)->FadeOut(fadeTime, -1.0f, 0.0f, -1.0f);
            *handle = NULL;
        } else {
            (*handle)->Stop(true);
            *handle = NULL;
        }
    }
}

void AudioManager::FadeOutSound3D(bool queued, int script, Sound3D** handle, float time) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.type = AC_FadeOutSound3D;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = time;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript3D(*handle, script)) {
        (*handle)->FadeOut(time, -1.0f, 0.0f, -1.0f);
    }
}

void AudioManager::SetSound3DPosition(bool queued, int script, Sound3D** handle, NiPoint3 position) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.points[0] = position;
        command.type = AC_SetSound3DPosition;
        command.objects[0] = handle;
        command.args[0] = script;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL) {
        if (!PlaysScript3D(*handle, script)) {
            *handle = NULL;
            return;
        }
        (*handle)->SetPosition3D(position);
    }
}

void AudioManager::SetSound3DVolume(bool queued, int script, Sound3D** handle, float volume) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.type = AC_SetSound3DVolume;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = volume;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript3D(*handle, script)) {
        (*handle)->SetVolume(volume, false);
    }
}

void AudioManager::SetSound3DPitchShift(bool queued, int script, Sound3D** handle, int pitch) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.args[1] = pitch;
        command.type = AC_SetSound3DPitchShift;
        command.objects[0] = handle;
        command.args[0] = script;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript3D(*handle, script)) {
        (*handle)->AddFlags(SPF_Pitch);
        (*handle)->SetPitch(pitch);
    }
}

void AudioManager::SetSound3DPitchShiftAndScale(bool queued, int script, Sound3D** handle, int pitch,
                                                float volumeScale) {
    if (!GetAudioSystem().IsInitialised()) {
        return;
    }
    if (queued) {
        AudioCommand command;
        command.args[1] = pitch;
        command.type = AC_SetSound3DPitchShiftAndScale;
        command.objects[0] = handle;
        command.args[0] = script;
        command.values[0] = volumeScale;
        m_queue.Post(command);
        return;
    }
    if (handle != NULL && *handle != NULL && PlaysScript3D(*handle, script)) {
        (*handle)->AddFlags(SPF_Pitch);
        (*handle)->SetVolumeScale(volumeScale);
        (*handle)->SetPitch(pitch);
    }
}

void AudioManager::SetSoundGroupVolume(bool queued, SoundGroup** group, int volume) {
    if (queued) {
        AudioCommand command;
        command.objects[0] = group;
        command.type = AC_SetSoundGroupVolume;
        command.args[0] = volume;
        m_queue.Post(command);
        return;
    }
    float groupVolume = PercentToVolume(volume);
    if (group != NULL && *group != NULL) {
        (*group)->SetVolume(groupVolume);
    }
}

void AudioManager::PlayMusic(bool queued, int script, int volume, int pan, int pitch, bool loop, float fadeTime,
                             bool fullFadeOut, Sound2D** handle, int variant) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.args[1] = fullFadeOut;
            command.args[2] = volume;
            command.args[6] = variant;
            command.args[3] = pan;
            command.values[0] = fadeTime;
            command.type = AC_PlayMusic;
            command.args[0] = script;
            command.args[4] = pitch;
            command.args[5] = loop;
            command.objects[0] = handle;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    float musicVolume = PercentToVolume(volume);
    float musicPan = PercentToPan(pan);
    g_audioSystem.PlayMusic(script, musicVolume, musicPan, pitch, loop, fadeTime, fullFadeOut, handle, variant);
    m_musicStarted = true;
}

void AudioManager::StartMusicTrack(bool queued, int script, int volume, Sound2D** handle, int variant) {
    if (m_queueDisabled && queued) {
        return;
    }
    m_musicStartTime = -1;
    if (queued) {
        AudioCommand command;
        command.args[1] = variant;
        command.type = AC_StartMusicTrack;
        command.args[0] = script;
        command.objects[0] = handle;
        command.args[2] = volume;
        m_queue.Post(command);
        return;
    }
    float musicVolume = PercentToVolume(volume);
    if (!CheckAudioSystem()) {
        return;
    }
#if defined(PIRATES_MODERN)
    GoldMusicLogPlay("AudioManager::StartMusicTrack", script, musicVolume, variant, false, 0.0f);
#endif
    g_audioSystem.m_music.Play(script, musicVolume, 0.5f, 0, false, 0.0f, false, handle, variant, true, true);
}

void AudioManager::QueueMusicTrack(bool queued, int script, int volume, Sound2D** handle, int variant) {
    if (!m_queueDisabled) {
        if (queued) {
            AudioCommand command;
            command.args[1] = variant;
            command.type = AC_QueueMusicTrack;
            command.args[0] = script;
            command.objects[0] = handle;
            command.args[2] = volume;
            m_queue.Post(command);
            return;
        }
    } else if (queued) {
        return;
    }
    float musicVolume = PercentToVolume(volume);
    if (!CheckAudioSystem()) {
        return;
    }
#if defined(PIRATES_MODERN)
    GoldMusicLogPlay("AudioManager::QueueMusicTrack", script, musicVolume, variant, false, 0.0f);
#endif
    g_audioSystem.m_music.Play(script, musicVolume, 0.5f, 0, false, 0.0f, false, handle, variant, true, false);
}

void AudioManager::StopMusic(bool queued, int script, float fadeTime) {
    if (queued) {
        AudioCommand command;
        command.args[0] = script;
        command.type = AC_StopMusic;
        command.values[0] = fadeTime;
        m_queue.Post(command);
        return;
    }
    int soundId = g_audioSystem.m_scripts2D[script].soundId;
    if (soundId != -1 && CheckAudioSystem()) {
        g_audioSystem.m_music.StopSound(soundId, fadeTime);
    }
}

void AudioManager::SetMusicVolume(bool queued, int script, Sound2D** handle, int volume) {
    if (queued) {
        AudioCommand command;
        command.args[1] = volume;
        command.type = AC_SetMusicVolume;
        command.objects[0] = handle;
        command.args[0] = script;
        m_queue.Post(command);
        return;
    }
    if (handle == NULL || *handle == NULL || (*handle)->GetScript2D() == NULL) {
        return;
    }
    if ((*handle)->GetScript2D() != NULL && (*handle)->GetScript2D()->id != script) {
        return;
    }
    g_audioSystem.m_music.SetVolume(volume * 0.01f);
}

int GetSceneSoundContext(int scene) {
    switch (scene) {
    case AS_Town:
        return SC_Town;
    case AS_ShipBattle:
        return SC_ShipBattle;
    case AS_Sailing:
        return SC_Sailing;
    case AS_DuelDeck0:
    case AS_DuelDeck1:
    case AS_DuelDeck2:
    case AS_DuelPool0:
    case AS_DuelPool1:
    case AS_DuelTavern:
    case AS_DuelRampart:
        return SC_DuelDeck0 + (scene - AS_DuelDeck0);
    case AS_Dance:
        return SC_Dance;
    case AS_Carib:
        return SC_Carib;
    case AS_LandBattle:
        return SC_LandBattle;
    case AS_Mansion:
        return SC_MansionGeneric;
    case AS_Tavern:
        return SC_Tavern;
    case AS_Opening:
        return SC_Opening;
    default:
        return -1;
    }
}

bool AudioManager::LoadDanceCues(int script, int variant) {
    String filename;
    String cueName;
    String waveName;
#ifdef PIRATES_BUGFIX
    // The original lets script == the script count through, one past the table.
    if (script < 0 || script >= g_audioSystem.m_script2DCount) {
#else
    if (script < 0 || script > g_audioSystem.m_script2DCount) {
#endif
        return false;
    }
    m_cues.Free();
    filename = g_audioSystem.GetSoundDefine(g_audioSystem.m_scripts2D[script].soundId)->filename;
    cueName = MakeSoundFileName(filename.m_chars, ".cue", variant);
    waveName = MakeSoundFileName(filename.m_chars, ".wav", variant);
    AssetEntry* cueFile = FindAsset(cueName.m_chars, NULL);
    AssetEntry* waveFile = FindAsset(waveName.m_chars, NULL);
#ifdef PIRATES_BUGFIX
    // A .cue file without its .wav read the missing wave's time through NULL; the .cue file is used as it is.
    if (cueFile == NULL || (waveFile != NULL && CompareFileTime(&cueFile->time, &waveFile->time) < 0)) {
#else
    if (cueFile == NULL || CompareFileTime(&cueFile->time, &waveFile->time) < 0) {
#endif
        m_cues.LoadWaveCues(waveName.m_chars);
    }
    if (m_cues.count == 0 && m_cues.LoadCueFile(cueName.m_chars) != CLR_Ok) {
        return false;
    }
    return true;
}

AudioThread::~AudioThread() {
    StopAndWait();
}
