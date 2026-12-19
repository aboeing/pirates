#include "audio/SharedSoundData.h"

#include <stdio.h>
#include <string.h>

#include "audio/AudioScripts.h"
#include "audio/AudioSystem.h"
#include "audio/GoldMusic.h"
#include "core/AssetIndex.h"
#include "core/FileStream.h"
#include "core/MathUtil.h"
#include "game/GameGlobals.h"

SoundPool<SharedSoundData> g_soundDataPool;
std::list<std::string> g_audioLog;
SoundPool<Sound2D> g_sound2DPool;
SoundPool<Sound3D> g_sound3DPool;

template <class T>
T* SoundPool<T>::Alloc() {
    if (m_free.empty()) {
        Grow(m_objects.size() * 2 + 1);
    }
    int index = m_free.back();
    m_free.pop_back();
    m_objects[index]->m_poolIndex = index;
    return m_objects[index];
}

template <class T>
bool SoundPool<T>::Grow(unsigned int count) {
    m_objects.reserve(count);
    m_free.reserve(count);
    int index = m_objects.size();
    for (unsigned int i = 0; i < count; i++) {
        T* object = new T;
        if (object == NULL) {
            return false;
        }
        object->m_poolIndex = -1;
        m_objects.push_back(object);
        m_free.push_back(index);
        index++;
    }
    return true;
}

template <class T>
void SoundPool<T>::Release(T* object) {
    m_free.push_back(object->m_poolIndex);
    object->m_poolIndex = -1;
}

template <class T>
void SoundPool<T>::Free() {
    for (unsigned int i = 0; i < m_objects.size(); i++) {
        if (m_objects[i] != NULL) {
            delete m_objects[i];
        }
    }
    std::vector<T*>().swap(m_objects);
    std::vector<int>().swap(m_free);
}

template class SoundPool<SharedSoundData>;
template class SoundPool<Sound2D>;
template class SoundPool<Sound3D>;

void Sound3DSettings::Reset() {
    position.x = 0.0f;
    position.y = 0.0f;
    position.z = 0.0f;
    lastPosition.x = 0.0f;
    lastPosition.y = 0.0f;
    lastPosition.z = 0.0f;
    front.x = 0.0f;
    front.y = 0.0f;
    front.z = 1.0f;
    up.x = 0.0f;
    up.y = 1.0f;
    up.z = 0.0f;
    listenerOffset.x = -1.0f;
    listenerOffset.y = -1.0f;
    listenerOffset.z = -1.0f;
    speed = 0.0f;
    coneInner = 360;
    coneOuter = 360;
    maxDistance = 1000.0f;
    pitch = 0;
    baseRate = 0;
    coneOuterVolume = 1.0f;
    minDistance = 1.0f;
    volume = 1.0f;
    volumeScale = 1.0f;
    fade = SoundFade();
}

void Sound3DParams::Reset() {
    soundId = -1;
    streamed = false;
    loopCount = 0;
    priority = 0;
    settings.Reset();
    finished = false;
    volumeFlag = false;
    node = NULL;
    script = NULL;
    flags = 0;
    endTime = 0.0f;
    nextPlayTime = 0.0f;
    variant = 0;
}

void SoundMemory::Reset() {
    soundId = -1;
    loadType = -1;
    refCount = 0;
    unloadPending = false;
    variantCount = 0;
    for (unsigned int i = 0; i < SOUND_VARIANT_COUNT; i++) {
        data[i] = NULL;
        size[i] = 0;
    }
}

void Sound2DParams::Reset() {
    soundId = -1;
    streamed = false;
    loopCount = 0;
    priority = 0;
    settings.pan = 0.5f;
    settings.pitch = 0;
    settings.baseRate = 0;
    settings.volume = 1.0f;
    settings.volumeScale = 1.0f;
    settings.fade = SoundFade();
    finished = false;
    volumeFlag = false;
    script = NULL;
    flags = 0;
    endTime = 0.0f;
    nextPlayTime = 0.0f;
    variant = 0;
    position = -1;
    reportStart = false;
}

String GetAssetEntryPath(AssetEntry* entry) {
    const char* folder;
    if (entry->container != NULL && entry->container->m_chars[entry->container->Length() - 1] != '\\') {
        folder = "";
    } else {
        folder = (entry->container != NULL ? entry->container : &g_emptyString)->m_chars;
    }
    return entry->path.m_chars + String(folder) + entry->name;
}

void SoundGroup::Start(int id, float volume) {
    m_id = id;
    m_scape = &g_audioSystem.m_soundScapes[id];
    if (m_scape == NULL) {
        return;
    }
    for (int i = 0; i < SOUNDSCAPE_SCRIPT_COUNT; i++) {
        if (m_scape->scripts[i].type == SCRIPT_2D) {
            Sound2D* sound = g_audioSystem.PlayScript2D(m_scape->scripts[i].script, false, false, -1.0f, -1.0f, -1,
                                                        -1, false);
            if (sound != NULL) {
                m_sounds2D.push_back(sound);
                m_count2D++;
            }
        } else if (m_scape->scripts[i].type == SCRIPT_3D) {
            Sound3D* sound = g_audioSystem.PlayScript3D(m_scape->scripts[i].script, false, NULL,
                                                        NiPoint3(-1.0f, -1.0f, -1.0f), -1.0f, -1, -1.0f, -1.0f, -1);
            if (sound != NULL) {
                m_sounds3D.push_back(sound);
                m_count3D++;
            }
        }
    }
    if (volume == -1.0f) {
        volume = (m_scape->minVolume +
                  RandomBelow(&g_audioRandomSeed, m_scape->maxVolume - m_scape->minVolume)) * 0.01f;
    }
    SetVolume(volume);
    m_active = true;
    m_started = true;
}

void SoundGroup::StopAll() {
    for (std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin(); it2D != m_sounds2D.end(); ++it2D) {
        (*it2D)->Stop(true);
    }
    for (std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin(); it3D != m_sounds3D.end(); ++it3D) {
        (*it3D)->Stop(true);
    }
    std::vector<Sound2D*>().swap(m_sounds2D);
    std::vector<Sound3D*>().swap(m_sounds3D);
    m_started = false;
    m_unused31 = false;
    m_active = false;
    m_count2D = 0;
    m_count3D = 0;
    m_fadeTarget = 0.0f;
    m_fadeStart = 0.0f;
    m_fadeFrom = 0.0f;
    m_volume = 1.0f;
    m_fadeTime = -1.0f;
    m_level = 1.0f;
}

void SoundGroup::Update(float elapsed) {
    float now = GetAudioSystem().GetTime();
    if (m_fadeTime != -1.0f) {
        if (m_fadeStart + m_fadeTime < now) {
            if (m_fadeTarget == 0.0f) {
                StopAll();
            } else {
                m_level = m_fadeTarget;
            }
        } else {
            m_level = (m_fadeTarget - m_fadeFrom) * ((now - m_fadeStart) / m_fadeTime) + m_fadeFrom;
        }
    }
    ApplyLevel2D();
    ApplyLevel3D();
}

void SoundGroup::FadeOut(float time) {
    m_fadeFrom = m_level;
    m_fadeTarget = 0.0f;
    m_fadeStart = GetAudioSystem().GetTime();
    m_fadeTime = time;
}

void SoundGroup::SetVolume(float volume) {
    m_volume = volume;
#ifdef PIRATES_BUGFIX
    // m_level is the fade's factor on top of m_volume (Update applies m_level * m_volume every frame): starting it
    // at the volume played every bed at volume squared once the first update ran (an 80% bed at 64%).
    m_level = 1.0f;
#else
    m_level = volume;
#endif
    float soundVolume = 1.0f;
    for (std::vector<Sound2D*>::iterator it2D = m_sounds2D.begin(); it2D != m_sounds2D.end(); ++it2D) {
        (*it2D)->GetVolume(&soundVolume);
        (*it2D)->SetVolumeScale(soundVolume * m_volume);
    }
    for (std::vector<Sound3D*>::iterator it3D = m_sounds3D.begin(); it3D != m_sounds3D.end(); ++it3D) {
        (*it3D)->GetVolume(&soundVolume);
        (*it3D)->SetVolumeScale(soundVolume * m_volume);
    }
}

void SoundGroup::Remove(Sound2D* sound) {
    for (std::vector<Sound2D*>::iterator it = m_sounds2D.begin(); it != m_sounds2D.end(); ++it) {
        if (*it == sound) {
            m_count2D--;
            m_sounds2D.erase(it);
            return;
        }
    }
}

void SoundGroup::ApplyLevel2D() {
    for (std::vector<Sound2D*>::iterator it = m_sounds2D.begin(); it != m_sounds2D.end(); ++it) {
        if ((*it)->IsPlaying()) {
            float soundVolume;
            (*it)->GetVolume(&soundVolume);
            (*it)->SetVolumeScale(m_level * m_volume * soundVolume);
        }
    }
}

void SoundGroup::ApplyLevel3D() {
    for (std::vector<Sound3D*>::iterator it = m_sounds3D.begin(); it != m_sounds3D.end(); ++it) {
        if ((*it)->IsPlaying()) {
            float soundVolume;
            (*it)->GetVolume(&soundVolume);
            (*it)->SetVolumeScale(m_level * m_volume * soundVolume);
        }
    }
}

bool SharedSoundData::SetMemory(SoundMemory* memory) {
    if (m_hasMemory) {
        return AudioError("SharedSoundData object is already initialized");
    }
    m_memory = *memory;
    m_hasMemory = true;
    return true;
}

void SharedSoundData::Destroy() {
    Unload();
    m_memory.Reset();
    m_hasMemory = false;
    g_soundDataPool.Release(this);
}

// The name of the sound file being looked for or loaded (MakeSoundFileName, the loaders).
static char s_soundFileName[512];

const char* MakeSoundFileName(const char* name, const char* extension, int variant) {
    char suffix[16];
    sprintf(suffix, "-%03d%s", variant, extension);
    strcpy(s_soundFileName, name);
    strcat(s_soundFileName, suffix);
    const char* path = FindSoundFile(s_soundFileName);
    if (path == NULL) {
        strcpy(s_soundFileName, name);
        strcat(s_soundFileName, extension);
        path = FindSoundFile(s_soundFileName);
    }
    return path;
}

bool SharedSoundData::Init(int soundId, int loadType, int variant, const char* name) {
    SoundMemory memory;
    if (!GetAudioSystem().IsInitialised()) {
        return false;
    }
    char fileName[512];
#if defined(PIRATES_MODERN)
    bool goldFile = false;
#endif
    if (name == NULL) {
        memory.soundId = soundId;
        memory.unloadPending = false;
        memory.variantCount = 0;
        memory.loadType = loadType;
        memory.size[0] = 0;
        memory.data[0] = NULL;
        SetMemory(&memory);
        strcpy(fileName, g_audioSystem.GetSoundDefine(m_memory.soundId)->filename);
#if defined(PIRATES_MODERN)
        // The redirect Sound2D::Open made, so the data and the sound that asked for it agree on the file. Streamed
        // loads only: a memory load of the same cue (a context preload) must stay the 2004 .wav, since
        // LoadSoundVariants cannot open a Gold path.
        const char* goldName =
            loadType == SLT_Streamed ? GoldMusicResolveFilename(m_memory.soundId, fileName, false) : fileName;
        goldFile = goldName != fileName;
        if (goldFile) {
            snprintf(fileName, sizeof(fileName), "%s", goldName);
        }
#endif
    } else {
        strcpy(fileName, name);
    }
    switch (m_memory.loadType) {
    case SLT_Static:
    case SLT_Dynamic:
        LoadSoundVariants(fileName, ".wav", &m_memory, variant);
        if (m_memory.variantCount == 0) {
            LoadSoundVariants(fileName, ".mp3", &m_memory, variant);
        }
        break;
    case SLT_Streamed: {
        // Streamed sets are numbered by file, not by slot, and none starts above -000, so the fix for sets that do
        // (CountSoundVariants, LoadSoundVariants) does not apply here.
        AssetStream stream;
#if defined(PIRATES_MODERN)
        // A Gold file is a full path outside the asset index; MakeSoundFileName would add a variant suffix and
        // extension, so it is opened as given.
        if (goldFile) {
            if (strlen(fileName) >= sizeof(s_soundFileName)) {
                GoldMusicTraceStream("stream-toolong", fileName, 0);
                return false;
            }
            variant = 0;
            strcpy(s_soundFileName, fileName);
            stream.Open(s_soundFileName, FM_Read, FF_None, FILE_STREAM_BUFFER_SIZE);
            m_memory.size[variant] = stream.GetLength();
            stream.Close();
            if (!g_audioSystem.OpenStream(this, s_soundFileName, variant)) {
                GoldMusicTraceStream("stream-openfail", s_soundFileName, (int)m_memory.size[variant]);
                return AudioError("Could not load 2D stream.");
            }
            GoldMusicTraceStream("stream-ok", s_soundFileName, (int)m_memory.size[variant]);
            break;
        }
#endif
        if (variant == -2) {
            variant = RandomBelow(&g_audioRandomSeed, CountSoundVariants(fileName));
        } else if (variant == -1) {
            variant = 0;
        }
        const char* path = MakeSoundFileName(fileName, ".wav", variant);
        if (path == NULL) {
            path = MakeSoundFileName(fileName, ".mp3", variant);
            if (path == NULL) {
                return false;
            }
        }
        strcpy(s_soundFileName, path);
        stream.Open(s_soundFileName, FM_Read, FF_None, FILE_STREAM_BUFFER_SIZE);
        m_memory.size[variant] = stream.GetLength();
        stream.Close();
        if (!g_audioSystem.OpenStream(this, s_soundFileName, variant)) {
            return AudioError("Could not load 2D stream.");
        }
        break;
    }
    }
    g_audioSystem.AddSoundData(this);
    return true;
}

bool SharedSoundData::Unload() {
    if (!GetAudioSystem().IsInitialised()) {
        return false;
    }
    if (m_memory.loadType != SLT_Streamed) {
        for (int i = 0; i < m_memory.variantCount; i++) {
            FreeMilesMemory(m_memory.data[i]);
        }
    }
    g_audioSystem.RemoveSoundData(this);
    return true;
}

bool SharedSoundData::AddRef() {
    m_memory.refCount++;
    return true;
}

bool SharedSoundData::Release() {
    if (m_memory.refCount <= 0) {
        AudioError("Could not decrement instances, too many decrements.");
    }
    m_memory.refCount--;
    return true;
}

#ifdef PIRATES_BUGFIX
// The number of the first numbered file there is above -000, or 0 when there is none within the SOUND_VARIANT_COUNT
// slots. Only asked once -000 and the plain file are missing: a set that starts at -001 (Capt2Vict) never loads in
// the original, which stops at the first missing number.
static int FirstVariantNumber(const char* name, const char* extension) {
    char path[256];
    for (int number = 1; number < SOUND_VARIANT_COUNT; number++) {
        sprintf(path, "%s-%03d%s", name, number, extension);
        if (AssetExists(path)) {
            return number;
        }
    }
    return 0;
}

// The files of a set that starts above -000, as many as follow each other.
static int CountVariantsFrom(const char* name, const char* extension, int first) {
    char path[256];
    int count = 0;
    for (;;) {
        sprintf(path, "%s-%03d%s", name, first + count, extension);
        if (!AssetExists(path)) {
            return count;
        }
        count++;
    }
}
#endif

int CountSoundVariants(const char* name) {
    char suffix[16];
    char path[256];
    int count = 0;
    for (;;) {
        strcpy(path, name);
        sprintf(suffix, "-%03d.wav", count);
        strcat(path, suffix);
        if (!AssetExists(path)) {
            break;
        }
        count++;
    }
    if (count == 0) {
        strcpy(path, name);
        strcat(path, ".wav");
        if (AssetExists(path)) {
            return 1;
        }
#ifdef PIRATES_BUGFIX
        // The variant picked from this count is a slot of LoadSoundVariants, which packs the files from the first.
        int first = FirstVariantNumber(name, ".wav");
        if (first > 0) {
            return CountVariantsFrom(name, ".wav", first);
        }
#endif
        for (;;) {
            strcpy(path, name);
            sprintf(suffix, "-%03d.mp3", count);
            strcat(path, suffix);
            if (!AssetExists(path)) {
                break;
            }
            count++;
        }
        if (count == 0) {
            strcpy(path, name);
            strcat(path, ".mp3");
            if (AssetExists(path)) {
                return 1;
            }
#ifdef PIRATES_BUGFIX
            first = FirstVariantNumber(name, ".mp3");
            if (first > 0) {
                return CountVariantsFrom(name, ".mp3", first);
            }
#endif
        }
    }
    return count;
}

size_t SharedSoundData::GetSize() {
    size_t size = 0;
    for (int i = 0; i < SOUND_VARIANT_COUNT; i++) {
        size += m_memory.size[i];
    }
    return size;
}

// Reads the file s_soundFileName as the next variant.
static __forceinline void LoadSoundVariant(SoundMemory* memory) {
    AssetStream stream;
    stream.Open(s_soundFileName, FM_Read, FF_None, FILE_STREAM_BUFFER_SIZE);
    DWORD size = stream.GetLength();
    memory->size[memory->variantCount] = size;
    memory->data[memory->variantCount] = g_audioSystem.AllocSoundMemory(size);
    stream.Read(memory->data[memory->variantCount], size);
    stream.Close();
    memory->variantCount++;
}

void SharedSoundData::LoadSoundVariants(const char* name, const char* extension, SoundMemory* memory, int variant) {
    char suffix[16];
    if (variant >= 0) {
        strcpy(s_soundFileName, name);
        sprintf(suffix, "-%03d%s", variant, extension);
        strcat(s_soundFileName, suffix);
        if (AssetExists(s_soundFileName)) {
            LoadSoundVariant(memory);
        }
    } else {
#ifdef PIRATES_BUGFIX
        // The original reads every numbered file there is into the SOUND_VARIANT_COUNT slots.
        while (memory->variantCount < SOUND_VARIANT_COUNT) {
#else
        for (;;) {
#endif
            strcpy(s_soundFileName, name);
            sprintf(suffix, "-%03d%s", memory->variantCount, extension);
            strcat(s_soundFileName, suffix);
            if (!AssetExists(s_soundFileName)) {
                break;
            }
            LoadSoundVariant(memory);
        }
    }
    if (memory->variantCount == 0) {
        strcpy(s_soundFileName, name);
        strcat(s_soundFileName, extension);
        if (AssetExists(s_soundFileName)) {
            LoadSoundVariant(memory);
        }
#ifdef PIRATES_BUGFIX
        else if (variant < 0) {
            // A set that starts above -000 (Capt2Vict-001, -002) loads from its first file, into slots from 0.
            int number = FirstVariantNumber(name, extension);
            while (number > 0 && memory->variantCount < SOUND_VARIANT_COUNT) {
                strcpy(s_soundFileName, name);
                sprintf(suffix, "-%03d%s", number++, extension);
                strcat(s_soundFileName, suffix);
                if (!AssetExists(s_soundFileName)) {
                    break;
                }
                LoadSoundVariant(memory);
            }
        }
#endif
    }
}

int SharedSoundData::GetRefCount() {
    return m_memory.refCount;
}

int SharedSoundData::GetLoadType() {
    return m_memory.loadType;
}

bool SharedSoundData::IsStreamed() {
    return m_memory.loadType == SLT_Streamed;
}

int SharedSoundData::GetSoundId() {
    return m_memory.soundId;
}

DWORD SharedSoundData::GetDataSize(int variant) {
    return m_memory.size[variant];
}

void* SharedSoundData::GetData(int variant) {
    return m_memory.data[variant];
}
