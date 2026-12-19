#include "audio/AudioSystem.h"

#include <algorithm>
#if defined(PIRATES_MACOS)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif
#include <mmsystem.h>
#include <new>
#include <stdarg.h>
#include <string.h>

#include "audio/GoldMusic.h"
#include "core/AssetIndex.h"
#include "core/FileStream.h"
#include "game/GameGlobals.h"

void AudioSettings::Reset() {
    m_use3D = true;
    m_unused0B = true;
    m_unused0C = true;
    m_unused0D = true;
#ifdef PIRATES_BUGFIX
    m_clock = 0;
#else
    m_clock = 0.0f;
#endif
    m_time = 0.0f;
    m_unused09 = false;
    m_unused0A = false;
    m_unused0E = false;
    m_unused0F = false;
    m_altVoiceLimit = 0;
    m_unused24 = 0;
    m_unused38 = 0;
    m_unused10 = 8;
    m_unused14 = 8;
    m_dopplerFactor = 1.0f;
    m_distanceFactor = 1.0f;
    m_voiceLimit = 256;
    m_unused1C = 64;
    m_unused28 = 256;
    m_bits = 16;
    m_sampleRate = 22050;
    m_channels = 2;
    m_3dDriverName = "";
    m_cacheLimit = 0;
    m_paused = false;
}

bool OutputSoundRemarksF3(int level, const char* format, ...) {
    if (!g_bOutputRemarks || (level != RL_Always && g_remarkLevels == 0)) {
        return false;
    }
    va_list args;
    va_start(args, format);
    return OutputRemarksVF(g_soundRemarkGroup, level, format, args);
}

// The index of item in list; -1 when it is not there.
template <class T>
static inline int IndexOf(std::vector<T>& list, T item) {
    int index = 0;
    for (typename std::vector<T>::iterator it = list.begin(); it != list.end(); ++it, ++index) {
        if (*it == item) {
            return index;
        }
    }
    return -1;
}

// A sound group fades from where it is; a group that is not fading starts from silence.
static inline void StartGroupFade(SoundGroup& group, float fadeTime) {
    if (group.m_fadeTime == -1.0f) {
        group.m_level = 0.0f;
    }
    group.m_fadeTime = fadeTime;
    group.m_fadeStart = GetAudioSystem().GetTime();
    group.m_fadeFrom = group.m_level;
    group.m_fadeTarget = group.m_volume;
}

AudioSystem::AudioSystem() : m_bytesAllocated(0) {
    m_driver = NULL;
    m_driver = new AudioDriver;
    Clear();
}

AudioSystem::~AudioSystem() {
    Shutdown();
    delete m_driver;
}

void AudioSystem::Clear() {
    m_initialised = false;
    m_settings.Reset();
    m_music.Reset();
    m_scapes.Reset();
    delete[] m_soundDefines;
    delete[] m_contextMasks;
    delete[] m_scripts2D;
    delete[] m_scripts3D;
    delete[] m_soundScapes;
    delete[] m_channels;
    m_soundDefines = NULL;
    m_soundDefineCount = 0;
    m_contextMasks = NULL;
    m_contextCount = 0;
    m_loadedContexts = 0;
    m_scripts2D = NULL;
    m_script2DCount = 0;
    m_scripts3D = NULL;
    m_script3DCount = 0;
    m_soundScapes = NULL;
    m_soundScapeCount = 0;
    m_unused740 = 0;
    m_channels = NULL;
    m_channelCount = 0;
    m_soundIdNames = NULL;
    m_contextNames = NULL;
    m_soundTypeNames = NULL;
    m_script2DNames = NULL;
    m_script3DNames = NULL;
    m_soundScapeNames = NULL;
    m_positionTypeNames = NULL;
    m_scriptTypeNames = NULL;
    m_loadTypeNames = NULL;
    m_unused009[0] = '\0';
    m_unused10D[0] = '\0';
    m_stats = AudioVoiceStats();
    m_volume = 1.0f;
    m_secondaryVolume = 1.0f;
    std::vector<SharedSoundData*>().swap(m_loadedSounds);
    std::vector<SharedSoundData*>().swap(m_cache);
    m_cacheSize = 0;
    m_listener = NULL;
    m_listenerMarkers.Reset();
    m_unused78C = NiPoint3(0.0f, 0.0f, 0.0f);
    m_startPosition = -1;
}

bool AudioSystem::Init(const AudioSettings* settings) {
    AudioReport("Initializing audio system...");
    if (m_driver == NULL) {
        return AudioError("The low-level audio system could not be instanciated.");
    }
    if (IsInitialised()) {
        return AudioError("Audio system has already been initialized.");
    }
    m_settings = *settings;
    m_driver->SetCallbacks(OnSampleEnd, OnStreamEnd, On3DSampleEnd, On3DStreamEnd, AllocMilesMemory, FreeMilesMemory);
    if (!m_driver->Init(m_settings.m_sampleRate, m_settings.m_bits, m_settings.m_channels, m_settings.m_use3D)) {
        return false;
    }
    m_secondaryVolume = 1.0f;
    m_volume = 1.0f;
    if (m_settings.m_use3D) {
        InitListener();
    }
    g_soundDataPool.Grow(100);
    g_sound2DPool.Grow(100);
    g_sound3DPool.Grow(100);
    if (!m_scapes.Reset()) {
        return false;
    }
    ResetMusic();
    m_settings.m_time = 0.0f;
    m_initialised = true;
#ifdef PIRATES_BUGFIX
    m_settings.m_clock = timeGetTime();
#else
    m_settings.m_clock = timeGetTime() * 0.001f;
#endif
    AudioReport("Successfully initialized audio system.");
    return true;
}

bool AudioSystem::InitListener() {
    AudioListenerParams params;
    return GetListener()->Init(&params);
}

void AudioSystem::Shutdown() {
    if (m_initialised) {
        m_scapes.Reset();
        if (CheckInitialised()) {
            m_music.StopAll();
        }
        DestroySounds2D();
        DestroySounds3D();
        DestroySoundData();
        m_initialised = false;
        g_sound2DPool.Free();
        g_sound3DPool.Free();
        g_soundDataPool.Free();
        if (m_settings.m_use3D) {
            ShutdownListener();
        }
        m_driver->Shutdown(m_settings.m_use3D);
        g_audioLog.clear();
    }
    Clear();
}

void AudioSystem::ShutdownListener() {
    if (m_listener != NULL) {
        m_listener->Shutdown();
        delete m_listener;
        m_listener = NULL;
    }
}

void AudioSystem::Update() {
    if (!CheckInitialised()) {
        return;
    }
#ifdef PIRATES_BUGFIX
    // The original kept the clock as float seconds of timeGetTime, the time since Windows started. A float has 24 bits:
    // after about 8 days that is 31 ms steps, after 24 days 125 ms, so elapsed came out 0 or negative on a third of
    // the updates (the sounds' moves and velocities, every fade). Fast startup keeps Windows' uptime across shutdowns.
    // Whole milliseconds since the last update instead; the unsigned difference also survives timeGetTime's wrap.
    DWORD now = timeGetTime();
    float elapsed = (now - m_settings.m_clock) * 0.001f;
    m_settings.m_clock = now;
#else
    float elapsed = (float)(timeGetTime() * 0.001 - m_settings.m_clock);
    m_settings.m_clock += elapsed;
#endif
    if (!m_settings.m_paused) {
        m_settings.m_time += elapsed;
    }
    if (m_listener != NULL) {
        m_listener->Update();
    }
    UpdateSoundVolumes();
    for (int i = 0; i < SOUNDSCAPE_INSTANCE_COUNT; i++) {
        m_scapes.instances[i].Update();
    }
    m_music.Update();
    UpdateGroups(elapsed);
    UpdateSounds2D(elapsed);
    UpdateSounds3D(elapsed);
    DestroyFinishedSounds();
    FreeUnloadedSoundData();
#if defined(PIRATES_MODERN)
    GoldMusicSnapshot();  // after the finished ones are gone, so it lists what is really live
#endif
    m_driver->Update(elapsed);
}

float AudioSystem::GetTime() {
    return m_settings.m_time;
}

bool AudioSystem::IsInitialised() {
    return m_initialised;
}

bool AudioSystem::GetVoiceStats(AudioVoiceStats* stats) {
    if (!CheckInitialised()) {
        return false;
    }
    *stats = m_stats;
    return true;
}

void AudioSystem::SetRolloffFactor(float factor) {
    if (!CheckInitialised()) {
        return;
    }
    m_driver->SetRolloffFactor(factor);
}

SharedSoundData* AudioSystem::AcquireSoundData(int soundId, int* offset) {
    if (soundId == -2) {
        if (m_loadedSounds.back()->GetData(0) == NULL) {
            return NULL;
        }
        m_loadedSounds.back()->AddRef();
        return m_loadedSounds.back();
    }
#if defined(PIRATES_MODERN)
    // Gold Music's file is one mp3 on disk outside the asset index, so a cue it claims (a one-shot sting that the
    // 2004 game loads from memory as .wav) is streamed whatever its define says. Checked before the loaded list
    // so a preloaded vanilla copy is never handed out for it.
    bool goldStreamed = GoldMusicClaimsCue(soundId);
#else
    bool goldStreamed = false;
#endif
    if (IsLoadType(soundId, SLT_Streamed) || goldStreamed) {
        SharedSoundData* data;
        if (GetAudioSystem().CreateSoundData(&data) && data->Init(soundId, SLT_Streamed, *offset, NULL)) {
            data->AddRef();
            return data;
        }
        return NULL;
    }
    for (std::vector<SharedSoundData*>::iterator it = m_loadedSounds.begin(); it != m_loadedSounds.end(); ++it) {
        if (soundId == (*it)->GetSoundId()) {
#if defined(PIRATES_MODERN)
            // A Gold stream of this cue (left until unloaded) is not the memory copy a non-streamed define wants.
            if ((*it)->IsStreamed() && !IsLoadType(soundId, SLT_Streamed)) {
                continue;
            }
#endif
            if (*offset >= (*it)->m_memory.variantCount) {
                *offset = 0;
            }
            if ((*it)->IsStreamed()) {
                if ((*it)->GetRefCount() > 0) {
                    return NULL;
                }
            } else if ((*it)->GetData(*offset) == NULL) {
                return NULL;
            }
            if (IsLoadType(soundId, SLT_Dynamic)) {
                MoveToCacheFront(*it);
            }
            (*it)->AddRef();
            return *it;
        }
    }
    if (IsLoadType(soundId, SLT_Dynamic)) {
        SharedSoundData* data;
        if (GetAudioSystem().CreateSoundData(&data) && data->Init(soundId, SLT_Dynamic, -2, NULL)) {
            data->AddRef();
            return data;
        }
    }
    return NULL;
}

bool AudioSystem::ReleaseSoundData(int soundId, SharedSoundData* data) {
    if (data == NULL) {
        return false;
    }
#if defined(PIRATES_MODERN)
    // By what was loaded, not by the define: a Gold-claimed cue is streamed whatever its define says.
    bool memoryCopy = soundId != -2 && !data->IsStreamed();
#else
    bool memoryCopy = soundId != -2 && !IsLoadType(soundId, SLT_Streamed);
#endif
    if (memoryCopy) {
        data->Release();
        if (data->GetRefCount() > 0) {
            return true;
        }
        if (IsInContexts(data->GetSoundId(), m_loadedContexts)) {
            return true;
        }
    }
    data->m_memory.unloadPending = true;
    return true;
}

const char* FindSoundFile(const char* name) {
    if (name == NULL) {
        return NULL;
    }
    if (g_pBaseAssetIndex == NULL) {
        strcpy(g_soundFilePath, name);
        return g_soundFilePath;
    }
    AssetEntry* entry = FindAsset(name, NULL);
    if (entry == NULL) {
        return NULL;
    }
    strcpy(g_soundFilePath, GetAssetEntryPath(entry).m_chars);
    return g_soundFilePath;
}

bool AudioSystem::FreeCache(size_t bytes) {
    size_t freed = 0;
    while (freed < bytes) {
        int last = (int)m_cache.size() - 1;
        SharedSoundData* data;
        for (; last >= 0; last--) {
            data = m_cache[last];
            if (data->GetRefCount() <= 0) {
                break;
            }
        }
        if (last < 0) {
            return false;
        }
        int index = IndexOf(m_loadedSounds, data);
        if (index == -1) {
            return false;
        }
        m_cache.erase(m_cache.begin() + last);
        freed += m_loadedSounds[index]->GetSize();
        m_loadedSounds[index]->m_memory.unloadPending = true;
    }
    return true;
}

bool AudioSystem::MoveToCacheFront(SharedSoundData* data) {
    int index = IndexOf(m_cache, data);
    if (index == -1) {
        return false;
    }
    m_cache.erase(m_cache.begin() + index);
    m_cache.insert(m_cache.begin(), data);
    return true;
}

bool AudioSystem::LoadContext(int context, int variant) {
    if (!CheckInitialised()) {
        return false;
    }
    for (int i = 0; i < m_soundDefineCount; i++) {
        if (!(m_soundDefines[i].contexts & m_contextMasks[context])) {
            continue;
        }
        if (IsStreamedSound(i) || IsLoadType(i, SLT_Dynamic)) {
            continue;
        }
        strcpy(g_soundFilePath, GetSoundDefine(i)->filename);
        char fileName[128];
        strcpy(fileName, g_soundFilePath);
        for (std::vector<SharedSoundData*>::iterator it = m_loadedSounds.begin(); it != m_loadedSounds.end(); ++it) {
            if ((*it)->GetSoundId() == i) {
                (*it)->m_memory.unloadPending = false;
                goto next;
            }
        }
        {
            SharedSoundData* data;
            if (!GetAudioSystem().CreateSoundData(&data) || !data->Init(i, SLT_Static, variant, NULL)) {
                return false;
            }
        }
    next:;
    }
#ifdef PIRATES_BUGFIX
    // A context loaded twice adds its bit twice, which carries into the next context's bit.
    m_loadedContexts |= m_contextMasks[context];
#else
    m_loadedContexts += m_contextMasks[context];
#endif
    return true;
}

bool AudioSystem::UnloadContexts(int keepMask) {
    if (!CheckInitialised()) {
        return false;
    }
    for (std::vector<SharedSoundData*>::iterator it = m_loadedSounds.begin(); it != m_loadedSounds.end(); ++it) {
        if (!IsInContexts((*it)->GetSoundId(), keepMask)) {
            (*it)->m_memory.unloadPending = true;
        }
    }
    m_loadedContexts = keepMask;
    return true;
}

void AudioSystem::ResetMusic() {
    if (!CheckInitialised()) {
        return;
    }
    m_music.Reset();
}

Sound2D* AudioSystem::PlayScript2D(int script, bool reportStart, bool volumeFlag, float volume, float pan, int pitch,
                                   int variant, bool prepare) {
    if (!CheckInitialised()) {
        return NULL;
    }
    Sound2DParams params;
    Sound2D* sound;
    bool play = true;
    if (!GetAudioSystem().CreateSound2D(&sound)) {
        return NULL;
    }
#ifdef PIRATES_BUGFIX
    // script == m_script2DCount read the row past the table.
    if (script < 0 || script >= m_script2DCount) {
#else
    if (script < 0 || script > m_script2DCount) {
#endif
        return NULL;
    }
    Script2D* row = &m_scripts2D[script];
    params.soundId = row->soundId;
    params.volumeFlag = volumeFlag;
    params.reportStart = reportStart;
    params.position = -1;
    if (reportStart) {
        m_startPosition = -1;
    }
    if (volume != -1.0f) {
        params.flags |= SPF_Volume;
        params.settings.volume = volume;
    }
    if (pan != -1.0f) {
        params.flags |= SPF_Position;
        params.settings.pan = pan;
    }
    if (pitch != -1) {
        params.flags |= SPF_Pitch;
        params.settings.pitch = pitch;
    }
    params.script = row;
    if (row->looping) {
        if (row->maxTimeDelay == 0 && row->minTimeDelay == 0) {
            params.loopCount = -1;
        } else {
            params.endTime = GetTime();
            play = false;
        }
    }
    params.variant = -2;
    if (variant != -1) {
        params.variant = variant;
    }
    sound->SetParams(&params);
    if (!sound->Init(NULL)) {
        return NULL;
    }
    Script2D* playing = sound->GetScript2D();
    if (playing != NULL && playing->taperForSoundtracks) {
        m_music.TaperFor(playing->lengthOfSound * 0.001f);
    }
    if (play) {
        if (!prepare) {
            sound->Play();
            return sound;
        }
    } else if (!prepare) {
        return sound;
    }
    if (sound->IsStreamed()) {
        m_driver->ServiceStream(AVT_Stream, sound->GetStream());
    }
    return sound;
}

Sound2D* AudioSystem::PlaySoundFile2D(const char* name, float volume, float pan, int pitch, bool volumeFlag) {
    if (!CheckInitialised()) {
        return NULL;
    }
    if (name == NULL) {
        return NULL;
    }
    Sound2DParams params;
    SoundMemory memory;
    AssetStream stream;
    const char* path = FindSoundFile(name);
    memory.unloadPending = true;
    memory.soundId = -2;
    if (stream.Open(path, FM_Read, FF_None, FILE_STREAM_BUFFER_SIZE) == FR_Ok) {
        memory.size[0] = stream.GetLength();
        memory.data[0] = AllocSoundMemory(memory.size[0]);
        stream.Read(memory.data[0], memory.size[0]);
        stream.Close();
        SharedSoundData* data;
        if (memory.data[0] != NULL && GetAudioSystem().CreateSoundData(&data)) {
            data->SetMemory(&memory);
            Sound2D* sound;
            if (data->Init(-1, SLT_Static, 0, name) && GetAudioSystem().CreateSound2D(&sound)) {
                params.settings.volume = volume;
                params.settings.pan = pan;
                params.volumeFlag = volumeFlag;
                params.soundId = -2;
                params.settings.pitch = pitch;
                sound->SetParams(&params);
                if (sound->Init(name)) {
                    sound->Play();
                    return sound;
                }
            }
        }
    }
    return NULL;
}

Sound3D* AudioSystem::PlayScript3D(int script, bool volumeFlag, NiAVObjectPtr spNode, NiPoint3 position, float volume,
                                   int pitch, float minDistance, float maxDistance, int variant) {
    if (!CheckInitialised()) {
        return NULL;
    }
    Sound3DParams params;
    Sound3D* sound;
    bool play = true;
    if (!GetAudioSystem().CreateSound3D(&sound)) {
        return NULL;
    }
    if (spNode != NULL) {
        params.flags |= SPF_Position;
        params.node = spNode;
        params.settings.position = spNode->GetWorldTranslate();
    } else if (position != NiPoint3(-1.0f, -1.0f, -1.0f)) {
        params.flags |= SPF_Position;
        params.settings.position = position;
    }
#ifdef PIRATES_BUGFIX
    // script == m_script3DCount read the row past the table.
    if (script < 0 || script >= m_script3DCount) {
#else
    if (script < 0 || script > m_script3DCount) {
#endif
        return NULL;
    }
    Script3D* row = &m_scripts3D[script];
    params.script = row;
    params.soundId = row->soundId;
    params.volumeFlag = volumeFlag;
    if (volume != -1.0f) {
        params.flags |= SPF_Volume;
        params.settings.volume = volume;
    }
    if (pitch != -1) {
        params.flags |= SPF_Pitch;
        params.settings.pitch = pitch;
    }
    if (maxDistance != -1.0f || minDistance != -1.0f) {
        params.flags |= SPF_Distances;
        params.settings.maxDistance = maxDistance;
        params.settings.minDistance = minDistance;
    }
    if (row->looping) {
        if (row->maxTimeDelay == 0 && row->minTimeDelay == 0) {
            params.loopCount = -1;
        } else {
            params.endTime = GetTime();
            play = false;
        }
    }
    params.variant = -2;
    if (variant != -1) {
        params.variant = variant;
    }
    sound->SetParams(&params);
    if (!sound->Init(NULL)) {
        return NULL;
    }
    Script3D* playing = sound->GetScript3D();
    if (playing != NULL && playing->taperForSoundtracks) {
        m_music.TaperFor(playing->lengthOfSound * 0.001f);
    }
    if (play) {
        sound->Play();
    }
    return sound;
}

Sound3DParams::~Sound3DParams() {
}

Sound3D* AudioSystem::PlaySoundFile3D(const char* name, NiPoint3 position, float volume, int pitch, float minDistance,
                                      float maxDistance, NiAVObjectPtr spNode) {
    if (!CheckInitialised()) {
        return NULL;
    }
    if (name == NULL) {
        return NULL;
    }
    Sound3DParams params;
    SoundMemory memory;
    AssetStream stream;
    FindSoundFile(name);
    memory.unloadPending = true;
    memory.soundId = -2;
    stream.Open(name, FM_Read, FF_None, FILE_STREAM_BUFFER_SIZE);
    memory.size[0] = stream.GetLength();
    memory.data[0] = AllocSoundMemory(memory.size[0]);
    stream.Read(memory.data[0], memory.size[0]);
    stream.Close();
    SharedSoundData* data;
    if (!GetAudioSystem().CreateSoundData(&data)) {
        return NULL;
    }
    data->SetMemory(&memory);
    Sound3D* sound;
    if (!data->Init(-1, SLT_Static, 0, name) || !GetAudioSystem().CreateSound3D(&sound)) {
        return NULL;
    }
    if (spNode != NULL) {
        params.node = spNode;
        params.settings.position = spNode->GetWorldTranslate();
    } else {
        params.settings.position = position;
    }
    params.settings.volume = volume;
    params.settings.maxDistance = maxDistance;
    params.settings.minDistance = minDistance;
    params.settings.pitch = pitch;
    params.soundId = -2;
    sound->SetParams(&params);
    if (!sound->Init(NULL)) {
        return NULL;
    }
    sound->Play();
    return sound;
}

SoundGroup* AudioSystem::PlaySoundGroup(int id, float volume, float fadeTime) {
    if (!CheckInitialised()) {
        return NULL;
    }
    int i;
    for (i = 0; i < SOUND_GROUP_COUNT; i++) {
        if (m_groups[i].m_active && m_groups[i].m_id == id) {
            StartGroupFade(m_groups[i], fadeTime);
            return &m_groups[i];
        }
    }
    for (i = 0; i < SOUND_GROUP_COUNT; i++) {
        if (!m_groups[i].m_active) {
            SoundGroup* group = &m_groups[i];
            group->Start(id, volume);
            if (m_groups[i].m_active && fadeTime > 0.0f) {
                StartGroupFade(*group, fadeTime);
            }
            return group;
        }
    }
    return NULL;
}

bool AudioSystem::PlayMusic(int script, float volume, float pan, int pitch, bool loop, float fadeTime,
                            bool fullFadeOut, Sound2D** handle, int variant) {
    if (!CheckInitialised()) {
        return false;
    }
#if defined(PIRATES_MODERN)
    GoldMusicLogPlay("AudioSystem::PlayMusic", script, volume, variant, loop, fadeTime);
#endif
    return m_music.Play(script, volume, pan, pitch, loop, fadeTime, fullFadeOut, handle, variant, false, false);
}

bool AudioSystem::PlayMusicIfIdle(int script, float volume, float pan, int pitch, bool loop, float fadeTime,
                                  bool fullFadeOut, Sound2D** handle, int variant) {
    if (!CheckInitialised()) {
        return false;
    }
    if (m_music.IsPlaying()) {
#if defined(PIRATES_MODERN)
        GoldMusicLog("music-play", "via=AudioSystem::PlayMusicIfIdle script=%d skipped=1", script);
#endif
        return false;
    }
#if defined(PIRATES_MODERN)
    GoldMusicLogPlay("AudioSystem::PlayMusicIfIdle", script, volume, variant, loop, fadeTime);
#endif
    return m_music.Play(script, volume, pan, pitch, loop, fadeTime, fullFadeOut, handle, variant, false, false);
}

void AudioSystem::AddSound2D(Sound2D* sound) {
    if (sound->IsStreamed()) {
        m_stats.m_streams++;
    } else {
        m_stats.m_count2D++;
    }
    m_sounds2D.push_back(sound);
}

void AudioSystem::RemoveSound2D(Sound2D* sound) {
    if (!IsInitialised()) {
        return;
    }
    for (int i = 0; i < SOUND_GROUP_COUNT; i++) {
        if (m_groups[i].m_active) {
            m_groups[i].Remove(sound);
        }
    }
    for (std::vector<Sound2D*>::iterator it = m_sounds2D.begin(); it != m_sounds2D.end(); ++it) {
        if (*it == sound) {
            m_sounds2D.erase(it);
            if (sound->IsStreamed()) {
                m_stats.m_streams--;
            } else {
                m_stats.m_count2D--;
            }
            return;
        }
    }
}

void AudioSystem::AddSoundData(SharedSoundData* data) {
    if (data->IsStreamed()) {
        m_stats.m_streamedData++;
    } else {
        m_stats.m_samples++;
    }
    m_loadedSounds.push_back(data);
    if (data->GetLoadType() == SLT_Dynamic) {
        AddToCache(data);
    }
}

void AudioSystem::RemoveSoundData(SharedSoundData* data) {
    for (std::vector<SharedSoundData*>::iterator it = m_loadedSounds.begin(); it != m_loadedSounds.end(); ++it) {
        if (*it == data) {
            if (data->IsStreamed()) {
                m_stats.m_streamedData--;
            } else {
                m_stats.m_samples--;
            }
            m_loadedSounds.erase(it);
            if (data->GetLoadType() == SLT_Dynamic) {
                RemoveFromCache(data);
            }
            return;
        }
    }
}

void AudioSystem::AddToCache(SharedSoundData* data) {
    size_t size = data->GetSize();
    if (m_cacheSize + size > m_settings.m_cacheLimit) {
        FreeCache(m_cacheSize - m_settings.m_cacheLimit + size);
    }
    m_cache.insert(m_cache.begin(), data);
    m_cacheSize += size;
}

void AudioSystem::RemoveFromCache(SharedSoundData* data) {
    for (std::vector<SharedSoundData*>::iterator it = m_cache.begin(); it != m_cache.end(); ++it) {
        if (*it == data) {
            m_cache.erase(it);
            m_cacheSize -= data->GetSize();
            return;
        }
    }
}

void AudioSystem::AddSound3D(Sound3D* sound) {
    if (sound->IsStreamed()) {
        m_stats.m_streams3D++;
    } else {
        m_stats.m_count3D++;
    }
    m_sounds3D.push_back(sound);
}

void AudioSystem::RemoveSound3D(Sound3D* sound) {
    if (!IsInitialised()) {
        return;
    }
    for (int i = 0; i < SOUND_GROUP_COUNT; i++) {
        SoundGroup& group = m_groups[i];
        if (group.m_active) {
            for (std::vector<Sound3D*>::iterator it = group.m_sounds3D.begin(); it != group.m_sounds3D.end(); ++it) {
                if (*it == sound) {
                    group.m_count3D--;
                    group.m_sounds3D.erase(it);
                    break;
                }
            }
        }
    }
    for (std::vector<Sound3D*>::iterator it = m_sounds3D.begin(); it != m_sounds3D.end(); ++it) {
        if (*it == sound) {
            m_sounds3D.erase(it);
            if (sound->IsStreamed()) {
                m_stats.m_streams3D--;
            } else {
                m_stats.m_count3D--;
            }
            return;
        }
    }
}

bool AudioSystem::CreateSound2D(Sound2D** sound) {
    if (!CheckInitialised()) {
        return false;
    }
    *sound = g_sound2DPool.Alloc();
    return true;
}

bool AudioSystem::CreateSound3D(Sound3D** sound) {
    if (!CheckInitialised()) {
        return false;
    }
    *sound = g_sound3DPool.Alloc();
    return true;
}

// A finished sound that a sound scape is playing: the scape goes on to its next script, or ends after its last.
static __forceinline void FinishScapeSound(SoundScapeSet& scapes, Sound* sound) {
    for (int i = 0; i < SOUNDSCAPE_INSTANCE_COUNT; i++) {
        SoundScapeInstance& scape = scapes.instances[i];
        if (scape.active && scape.sound != NULL && sound == scape.sound) {
            int script = scape.FirstScript();
            if (script != -1) {
                if (scape.scripts[(script + 1) % SOUNDSCAPE_SCRIPT_COUNT] == -1) {
                    scape.Reset();
                } else {
                    scape.scripts[script] = -1;
                    scape.startNext = true;
                }
                return;
            }
        }
    }
}

void AudioSystem::DestroyFinishedSounds() {
    std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin();
    while (it2D != m_sounds2D.end()) {
        if (!(*it2D)->IsFinished()) {
            ++it2D;
            continue;
        }
        FinishScapeSound(m_scapes, *it2D);
        if (m_music.m_next.sound == *it2D) {
            m_music.m_next.Reset();
        }
        if (m_music.m_current.sound == *it2D) {
            m_music.m_current.Reset();
        }
        (*it2D)->Destroy();
        it2D = m_sounds2D.begin();
    }
    std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin();
    while (it3D != m_sounds3D.end()) {
        if (!(*it3D)->IsFinished()) {
            ++it3D;
            continue;
        }
        FinishScapeSound(m_scapes, *it3D);
        (*it3D)->Destroy();
        it3D = m_sounds3D.begin();
    }
}

void AudioSystem::FreeUnloadedSoundData() {
    std::vector<SharedSoundData*>::iterator it = m_loadedSounds.begin();
    while (it != m_loadedSounds.end()) {
        if ((*it)->m_memory.unloadPending && (*it)->GetRefCount() <= 0) {
            (*it)->Destroy();
            it = m_loadedSounds.begin();
        } else {
            ++it;
        }
    }
}

bool AudioSystem::CreateSoundData(SharedSoundData** data) {
    if (!CheckInitialised()) {
        return false;
    }
    *data = g_soundDataPool.Alloc();
    return true;
}

AudioListener* AudioSystem::GetListener() {
    if (m_listener == NULL) {
        m_listener = new AudioListener;
    }
    return m_listener;
}

bool AudioSystem::SetVolume(float volume) {
    if (!CheckInitialised()) {
        return false;
    }
    if (volume < 0.0f) {
        volume = 0.0f;
    } else if (volume > 1.0f) {
        volume = 1.0f;
    }
    m_volume = volume;
    for (std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin(); it2D != m_sounds2D.end(); ++it2D) {
        float current;
        (*it2D)->GetVolume(&current);
        (*it2D)->SetVolume(current, false);
    }
    for (std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin(); it3D != m_sounds3D.end(); ++it3D) {
        float current;
        (*it3D)->GetVolume(&current);
        (*it3D)->SetVolume(current, false);
    }
    return true;
}

bool AudioSystem::GetVolume(float* volume) {
    *volume = 0.0f;
    if (!CheckInitialised()) {
        return false;
    }
    *volume = m_volume;
    return true;
}

bool AudioSystem::SetSecondaryVolume(float value) {
    if (!CheckInitialised()) {
        return false;
    }
    if (value < 0.0f) {
        value = 0.0f;
    } else if (value > 1.0f) {
        value = 1.0f;
    }
    m_secondaryVolume = value;
    return true;
}

bool AudioSystem::GetSecondaryVolume(float* value) {
    *value = 0.0f;
    if (!CheckInitialised()) {
        return false;
    }
    *value = m_secondaryVolume;
    return true;
}

bool AudioSystem::StopSoundScapes() {
    if (!CheckInitialised()) {
        return false;
    }
    m_scapes.Clear();
    for (std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin(); it2D != m_sounds2D.end(); ++it2D) {
        (*it2D)->Halt();
    }
    for (std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin(); it3D != m_sounds3D.end(); ++it3D) {
        (*it3D)->Halt();
    }
    return true;
}

bool AudioSystem::Pause(bool keepGeneric) {
    if (!CheckInitialised()) {
        return false;
    }
    for (std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin(); it2D != m_sounds2D.end(); ++it2D) {
        int soundId = (*it2D)->GetSoundId();
        if (!keepGeneric || !(m_contextMasks[SC_Generic] & m_soundDefines[soundId].contexts)) {
            (*it2D)->Pause();
        }
    }
    for (std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin(); it3D != m_sounds3D.end(); ++it3D) {
        int soundId = (*it3D)->GetSoundId();
        if (!keepGeneric || !(m_contextMasks[SC_Generic] & m_soundDefines[soundId].contexts)) {
            (*it3D)->Pause();
        }
    }
    m_settings.m_paused = true;
    return true;
}

bool AudioSystem::Resume() {
    if (!CheckInitialised()) {
        return false;
    }
    for (std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin(); it2D != m_sounds2D.end(); ++it2D) {
        if ((*it2D)->IsPaused()) {
            (*it2D)->Play();
        }
    }
    for (std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin(); it3D != m_sounds3D.end(); ++it3D) {
        if ((*it3D)->IsPaused()) {
            (*it3D)->Play();
        }
    }
    m_settings.m_paused = false;
    return true;
}

float AudioSystem::GetDopplerFactor() {
    return m_settings.m_dopplerFactor;
}

void AudioSystem::SetDopplerFactor(float factor) {
    m_settings.m_dopplerFactor = factor;
    m_driver->SetDopplerFactor(factor);
}

float AudioSystem::GetDistanceFactor() {
    return m_settings.m_distanceFactor;
}

void AudioSystem::SetDistanceFactor(float value) {
    m_settings.m_distanceFactor = value;
    m_driver->SetDistanceFactor(value);
}

void* AudioSystem::AllocSoundMemory(size_t size) {
    size_t total = size + 16;
    unsigned char* block = new unsigned char[total];
    m_bytesAllocated += total;
    unsigned char* aligned;
    if ((size_t)block & 15) {
        aligned = (unsigned char*)(((size_t)block & ~(size_t)15) + 16);
    } else {
        aligned = block + 16;
    }
    aligned[-1] = (unsigned char)(aligned - block);
    return aligned;
}

void AudioListenerMarkers::Reset() {
    unused04.x = 0.0f;
    unused04.y = 0.0f;
    visible = false;
    unused04.z = 0.0f;
    unused10.x = 0.0f;
    unused10.y = 0.0f;
    unused10.z = 0.0f;
}

// A NULL-terminated list of names made by the definition loaders (new char[AUDIO_NAME_SIZE] each).
static inline void FreeNameList(char** const& list) {
    for (int i = 0; list[i] != NULL; i++) {
#ifdef PIRATES_BUGFIX
        // The names are arrays: delete[], not delete.
        delete[] list[i];
#else
        delete list[i];
#endif
    }
    delete[] list;
}

void AudioSystem::FreeNameLists(bool keepScriptNames) {
    FreeNameList(m_soundIdNames);
    FreeNameList(m_contextNames);
    FreeNameList(m_soundTypeNames);
    if (!keepScriptNames) {
        FreeNameList(m_script2DNames);
        FreeNameList(m_script3DNames);
        FreeNameList(m_soundScapeNames);
    }
    FreeNameList(m_positionTypeNames);
    FreeNameList(m_scriptTypeNames);
    FreeNameList(m_loadTypeNames);
}

// The index of name in list, by _stricmp; notFound when it is not there.
static inline int FindNameIn(char** const& list, const char* name, int notFound) {
    for (int i = 0; list[i] != NULL; i++) {
        if (_stricmp(name, list[i]) == 0) {
            return i;
        }
    }
    return notFound;
}

int AudioSystem::FindName(int list, const char* name) {
    switch (list) {
    case ANL_SoundId:
        return FindSoundId(name);
    case ANL_Context:
        return FindContext(name);
    case ANL_SoundType:
        return FindSoundType(name);
    case ANL_Script2D:
        return FindNameIn(m_script2DNames, name, 0);
    case ANL_Script3D:
        return FindNameIn(m_script3DNames, name, 0);
    case ANL_SoundScape:
        return FindNameIn(m_soundScapeNames, name, 0);
    case ANL_PositionType:
        return FindPositionType(name);
    case ANL_ScriptType:
        return FindScriptType(name);
    case ANL_LoadType:
        return FindLoadType(name);
    default:
        return -1;
    }
}

int AudioSystem::FindContext(const char* name) {
    return FindNameIn(m_contextNames, name, 0);
}

int AudioSystem::FindSoundType(const char* name) {
    return FindNameIn(m_soundTypeNames, name, 0);
}

int AudioSystem::FindSoundId(const char* name) {
    return FindNameIn(m_soundIdNames, name, 0);
}

int AudioSystem::FindPositionType(const char* name) {
    return FindNameIn(m_positionTypeNames, name, 0);
}

int AudioSystem::FindScriptType(const char* name) {
    if (_stricmp(name, "") == 0) {
        return 0;
    }
    return FindNameIn(m_scriptTypeNames, name, 0);
}

int AudioSystem::FindLoadType(const char* name) {
    if (_stricmp(name, "") == 0) {
        return -1;
    }
    return FindNameIn(m_loadTypeNames, name, -1);
}

bool AudioSystem::OpenStream(SharedSoundData* data, const char* name, int variant) {
    if (data == NULL || name == NULL) {
        return false;
    }
    bool isMp3 = false;
    if (_strnicmp(name + strlen(name) - 4, ".mp3", 4) == 0) {
        isMp3 = true;
    }
    int stream = m_driver->Open(AVT_Stream, name, data->GetDataSize(variant), isMp3);
    if (stream == -1) {
        return false;
    }
    data->m_stream = stream;
    return true;
}

bool AudioSystem::StealVoice2D(Sound2D* sound) {
    std::sort(m_sounds2D.begin(), m_sounds2D.end(), Sound2DLess());
    if (!m_sounds2D.empty() && sound != NULL) {
        Sound2D* least = m_sounds2D.front();
        if (Sound2DLess()(sound, least)) {
            return false;
        }
        least->Shutdown();
    }
    return true;
}

bool AudioSystem::StealVoice3D(Sound3D* sound) {
    std::sort(m_sounds3D.begin(), m_sounds3D.end(), Sound3DLess());
    if (!m_sounds3D.empty() && sound != NULL) {
        Sound3D* least = m_sounds3D.front();
        if (Sound3DLess()(sound, least)) {
            return false;
        }
        least->Shutdown();
    }
    return true;
}

void AudioSystem::DestroySounds2D() {
    while (m_sounds2D.begin() != m_sounds2D.end()) {
        m_sounds2D.front()->Destroy();
    }
    std::vector<Sound2D*>().swap(m_sounds2D);
}

void AudioSystem::DestroySounds3D() {
    while (m_sounds3D.begin() != m_sounds3D.end()) {
        m_sounds3D.front()->Destroy();
    }
    std::vector<Sound3D*>().swap(m_sounds3D);
}

void AudioSystem::DestroySoundData() {
    while (m_loadedSounds.begin() != m_loadedSounds.end()) {
        m_loadedSounds.front()->Destroy();
    }
    std::vector<SharedSoundData*>().swap(m_loadedSounds);
}

// The fade's part of the update: a fade out that has ended stops the sound, one in has ended; otherwise the volume
// follows the fade.
template <class T>
static inline void UpdateFadeVolumes(AudioSystem& system, std::vector<T*>& sounds) {
    for (typename std::vector<T*>::iterator it = sounds.begin(); it != sounds.end(); ++it) {
        if ((*it)->GetFadeState() == SoundFade::SFS_OutDone) {
            (*it)->Stop(true);
        } else if ((*it)->GetFadeState() == SoundFade::SFS_InDone) {
            (*it)->GetFade().state = SoundFade::SFS_None;
        } else if ((*it)->GetFadeState() != SoundFade::SFS_None) {
            T* sound = *it;
            sound->SetVolume(sound->UpdateFade(system.GetTime()), false);
        }
    }
}

void AudioSystem::UpdateSoundVolumes() {
    UpdateFadeVolumes(*this, m_sounds2D);
    UpdateFadeVolumes(*this, m_sounds3D);
}

void AudioSystem::UpdateSounds2D(float elapsed) {
    for (std::vector<Sound2D*>::iterator it = m_sounds2D.begin(); it != m_sounds2D.end(); ++it) {
        (*it)->Update(elapsed);
    }
}

void AudioSystem::UpdateSounds3D(float elapsed) {
    for (std::vector<Sound3D*>::iterator it = m_sounds3D.begin(); it != m_sounds3D.end(); ++it) {
        (*it)->Update(elapsed);
    }
}

bool AudioSystem::IsInContexts(int soundId, int mask) {
    if (mask == 0) {
        return false;
    }
    for (int i = 0; i < m_contextCount; i++) {
        if ((mask & m_contextMasks[i]) != 0 && (m_soundDefines[soundId].contexts & m_contextMasks[i]) != 0) {
            return true;
        }
    }
    return false;
}

void AudioSystem::UpdateGroups(float elapsed) {
    for (int i = 0; i < SOUND_GROUP_COUNT; i++) {
        if (m_groups[i].m_active) {
            m_groups[i].Update(elapsed);
        }
    }
}

void OnSampleEnd(int sample) {
    for (std::vector<Sound2D*>::iterator it = g_audioSystem.m_sounds2D.begin(); it != g_audioSystem.m_sounds2D.end();
         ++it) {
        if (!(*it)->IsStreamed() && (*it)->GetSample() == sample) {
            (*it)->OnEnd();
            return;
        }
    }
}

void On3DSampleEnd(int sample) {
    for (std::vector<Sound3D*>::iterator it = g_audioSystem.m_sounds3D.begin(); it != g_audioSystem.m_sounds3D.end();
         ++it) {
        if (!(*it)->IsStreamed() && (*it)->m_sample == sample) {
            (*it)->OnEnd();
            return;
        }
    }
}

void OnStreamEnd(int stream) {
    for (std::vector<Sound2D*>::iterator it = g_audioSystem.m_sounds2D.begin(); it != g_audioSystem.m_sounds2D.end();
         ++it) {
        if ((*it)->IsStreamed() && (*it)->GetStream() == stream) {
            (*it)->OnEnd();
            return;
        }
    }
}

void On3DStreamEnd(int stream) {
    for (std::vector<Sound3D*>::iterator it = g_audioSystem.m_sounds3D.begin(); it != g_audioSystem.m_sounds3D.end();
         ++it) {
        if ((*it)->IsStreamed() && (*it)->m_stream == stream) {
            (*it)->OnEnd();
            return;
        }
    }
}

void* AllocMilesMemory(size_t size) {
    size_t total = size + 16;
    unsigned char* block = new unsigned char[total];
    g_audioSystem.m_bytesAllocated += total;
    unsigned char* aligned;
    if ((size_t)block & 15) {
        aligned = (unsigned char*)(((size_t)block & ~(size_t)15) + 16);
    } else {
        aligned = block + 16;
    }
    aligned[-1] = (unsigned char)(aligned - block);
    return aligned;
}

void FreeMilesMemory(void* block) {
    unsigned char* start = (unsigned char*)block - ((signed char*)block)[-1];
    g_audioSystem.m_bytesAllocated -= _msize(start);
    delete[] start;
}
