#include "audio/Sound.h"

#include <string.h>

#include "audio/AudioDriver.h"
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
#include "audio/AudioScripts.h"
#endif
#include "audio/AudioSystem.h"
#if defined(PIRATES_MODERN)
#include "audio/GoldMusic.h"
#endif
#include "audio/SharedSoundData.h"
#include "core/MathUtil.h"
#include "game/GameGlobals.h"

#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
// The elevation (degrees above the listener's horizon, negative below) the headphone audio hears a script-placed
// sound from. GetPlacement puts these sounds level with the listener, so without a row they come from the horizon;
// the gulls, birds and creaks are not there. The ship battle's splashes and sail sounds sit on the listener by
// decision (0). A row with two values is a random one in the range, drawn for every play.
struct ScriptElevation {
    int script;  // eScript3D
    float minDegrees;
    float maxDegrees;
};

static const ScriptElevation s_scriptElevations[] = {
    {S3D_Sailing_SeagullsGroup, 20.0f, 45.0f},
    {S3D_Sailing_SeagullSingle, 20.0f, 45.0f},
    {S3D_Sailing_SeagullSingleAmb, 20.0f, 45.0f},
    {S3D_Sailing_Birds, 20.0f, 45.0f},
    {S3D_LandBattle_Birds, 20.0f, 45.0f},
    {S3D_Duel_Bird, 20.0f, 45.0f},
    {S3D_LandBattle_BirdsDisperse1, 30.0f, 45.0f},
    {S3D_LandBattle_BirdsDisperse2, 30.0f, 45.0f},
    {S3D_LandBattle_BirdsDisperse3, 30.0f, 45.0f},
    {S3D_LandBattle_BirdsDisperse4, 30.0f, 45.0f},
    {S3D_LandBattle_BirdsSquak, 25.0f, 40.0f},
    {S3D_Sailing_ThunderStorm, 20.0f, 20.0f},
    {S3D_Town_Owl, 25.0f, 25.0f},
    {S3D_Sailing_WindInSail, 10.0f, 10.0f},
    {S3D_ShipBattle_WindAgainst, 10.0f, 10.0f},
    {S3D_Sailing_ToFullSail, 10.0f, 10.0f},
    {S3D_Sailing_FromFullSail, 10.0f, 10.0f},
    {S3D_Sailing_SailsStorm, 10.0f, 10.0f},
    {S3D_Sailing_GustStorm, 10.0f, 10.0f},
    {S3D_Carib_MerchantPulley, 10.0f, 10.0f},
    {S3D_Carib_ShipwrightPulley, 10.0f, 10.0f},
    {S3D_Sailing_ShipWake, -10.0f, -10.0f},
    {S3D_ShipBattle_Wake, -10.0f, -10.0f},
    {S3D_Sailing_SplashLeft, -10.0f, -10.0f},
    {S3D_Sailing_SplashRight, -10.0f, -10.0f},
    {S3D_Sailing_SplashLeftChase, -10.0f, -10.0f},
    {S3D_Sailing_SplashRightChase, -10.0f, -10.0f},
    {S3D_Sailing_Reef, -10.0f, -10.0f},
    {S3D_Sailing_SplashStorm, -10.0f, -10.0f},
    {S3D_Town_Crickets, -10.0f, -10.0f},
    {S3D_Town_Mice, -15.0f, -15.0f},
    // Level by decision: they sit on the listener, and without a row a raised battle listener would hear them below.
    {S3D_ShipBattle_SplashLeft, 0.0f, 0.0f},
    {S3D_ShipBattle_SplashRight, 0.0f, 0.0f},
    {S3D_ShipBattle_SailUp, 0.0f, 0.0f},
    {S3D_ShipBattle_SailDown, 0.0f, 0.0f},
    {S3D_Sailing_Creak, -5.0f, -5.0f},
    {S3D_Sailing_CreakChase, -5.0f, -5.0f},
    {S3D_Sailing_CreakStorm, -5.0f, -5.0f},
    {S3D_Carib_Chickens, -5.0f, -5.0f},
    {S3D_Carib_Pigs, -5.0f, -5.0f},
    {S3D_Carib_Sheep, -5.0f, -5.0f},
};

// How much of a 3D sound goes to the scene's reverb, as a multiplier of the scene's amount (AudioManager.cpp), by its
// script: wet 1.0, light 0.4; a script not here is dry. The duel's hit, parry and miss cues (the weapons, the
// reactions, the swooshes), the stealth alerts, the animals outdoors and the sea are all dry, and the town sneak's
// crew loop (CrewSneak) was decided dry; the 2D scripts are in
// Sound.cpp.
static const float REVERB_WET = 1.0f;
static const float REVERB_LIGHT = 0.4f;

struct ScriptReverb3D {
    int script;  // eScript3D
    float send;
};

static const ScriptReverb3D s_reverb3DScripts[] = {
    // The cannon salute at the port (also at sea, where the scene has no room).
    {S3D_Sailing_ECannon, REVERB_WET},
    // The merchant's and shipwright's work.
    {S3D_Carib_BoardDrop, REVERB_LIGHT},
    {S3D_Carib_Hammer, REVERB_LIGHT},
    {S3D_Carib_Saw, REVERB_LIGHT},
    {S3D_Carib_ShipwrightCreak, REVERB_LIGHT},
    {S3D_Carib_MerchantPulley, REVERB_LIGHT},
    {S3D_Carib_ShipwrightPulley, REVERB_LIGHT},
    {S3D_Carib_ShipwrightVox, REVERB_LIGHT},
    // The duels at the courtyard, the fountain and the tavern: the fountain, the props and the movement wet, birds,
    // fire and voices light.
    {S3D_Duel_Fountain, REVERB_WET},
    {S3D_Duel_RopeCreak, REVERB_WET},
    {S3D_Duel_PMissed, REVERB_LIGHT},
    {S3D_Duel_Chair, REVERB_WET},
    {S3D_Duel_Bottle, REVERB_WET},
    {S3D_Duel_Cough, REVERB_WET},
    {S3D_Duel_FeetLand, REVERB_WET},
    {S3D_Duel_ChopStep, REVERB_WET},
    {S3D_Duel_FootRegular1, REVERB_WET},
    {S3D_Duel_WarriorFoot, REVERB_WET},
    {S3D_Duel_PullSwordStep, REVERB_WET},
    {S3D_Duel_FootSlide2, REVERB_WET},
    {S3D_Duel_GovFoot1, REVERB_WET},
    {S3D_Duel_FootHard, REVERB_WET},
    {S3D_Duel_FootSoft, REVERB_WET},
    {S3D_Duel_FootGalNorm, REVERB_WET},
    {S3D_Duel_StaffTap1, REVERB_WET},
    {S3D_Duel_Jump2, REVERB_WET},
    {S3D_Duel_BodyFall, REVERB_WET},
    {S3D_Duel_Clothes1, REVERB_WET},
    {S3D_Duel_Armour, REVERB_WET},
    {S3D_Duel_Vest, REVERB_WET},
    {S3D_Duel_Bird, REVERB_LIGHT},
    {S3D_Duel_Fire, REVERB_LIGHT},
    {S3D_Duel_FireVariant, REVERB_LIGHT},
    {S3D_Duel_PSurrender, REVERB_LIGHT},
    {S3D_Duel_PTaunt, REVERB_LIGHT},
    {S3D_Duel_PVictory, REVERB_LIGHT},
    {S3D_Duel_PHitVoice, REVERB_LIGHT},
    {S3D_Duel_Scream, REVERB_LIGHT},
    {S3D_Duel_Grunt1, REVERB_LIGHT},
    {S3D_Duel_Grunt2, REVERB_LIGHT},
    {S3D_Duel_PCAhha, REVERB_LIGHT},
    {S3D_Duel_OPAhha, REVERB_LIGHT},
    {S3D_Duel_Capt1Hit, REVERB_LIGHT},  {S3D_Duel_Capt1Miss, REVERB_LIGHT},  {S3D_Duel_Capt1Surr, REVERB_LIGHT},
    {S3D_Duel_Capt1Taunt, REVERB_LIGHT}, {S3D_Duel_Capt1Vict, REVERB_LIGHT},
    {S3D_Duel_Capt2Hit, REVERB_LIGHT},  {S3D_Duel_Capt2Miss, REVERB_LIGHT},  {S3D_Duel_Capt2Surr, REVERB_LIGHT},
    {S3D_Duel_Capt2Taunt, REVERB_LIGHT}, {S3D_Duel_Capt2Vict, REVERB_LIGHT},
    {S3D_Duel_Capt3Hit, REVERB_LIGHT},  {S3D_Duel_Capt3Miss, REVERB_LIGHT},  {S3D_Duel_Capt3Surr, REVERB_LIGHT},
    {S3D_Duel_Capt3Taunt, REVERB_LIGHT}, {S3D_Duel_Capt3Vict, REVERB_LIGHT},
    {S3D_Duel_Capt4Hit, REVERB_LIGHT},  {S3D_Duel_Capt4Miss, REVERB_LIGHT},  {S3D_Duel_Capt4Surr, REVERB_LIGHT},
    {S3D_Duel_Capt4Taunt, REVERB_LIGHT}, {S3D_Duel_Capt4Vict, REVERB_LIGHT},
    {S3D_Duel_Pir1Hit, REVERB_LIGHT},   {S3D_Duel_Pir1Miss, REVERB_LIGHT},   {S3D_Duel_Pir1Surr, REVERB_LIGHT},
    {S3D_Duel_Pir1Taunt, REVERB_LIGHT}, {S3D_Duel_Pir1Vict, REVERB_LIGHT},
    {S3D_Duel_Pir2Hit, REVERB_LIGHT},   {S3D_Duel_Pir2Miss, REVERB_LIGHT},   {S3D_Duel_Pir2Surr, REVERB_LIGHT},
    {S3D_Duel_Pir2Taunt, REVERB_LIGHT}, {S3D_Duel_Pir2Vict, REVERB_LIGHT},
    {S3D_Duel_UberHit, REVERB_LIGHT},   {S3D_Duel_UberMiss, REVERB_LIGHT},   {S3D_Duel_UberSurrender, REVERB_LIGHT},
    {S3D_Duel_UberTaunt, REVERB_LIGHT}, {S3D_Duel_UberVictory, REVERB_LIGHT},
    // The town sneak: the player's and the guards' foley and the buildings' tones light; the alerts, the crickets, the
    // owl, the dog and the mice dry.
    {S3D_Town_SneakWalk, REVERB_LIGHT},
    {S3D_Town_SneakRun, REVERB_LIGHT},
    {S3D_Town_WallGrab, REVERB_LIGHT},
    {S3D_Town_WallJump, REVERB_LIGHT},
    {S3D_Town_WallLand, REVERB_LIGHT},
    {S3D_Town_BonkHit, REVERB_LIGHT},
    {S3D_Town_BonkSwoosh, REVERB_LIGHT},
    {S3D_Town_BonkGrunt, REVERB_LIGHT},
    {S3D_Town_GuardFall, REVERB_LIGHT},
    {S3D_Town_GuardFallFace, REVERB_LIGHT},
    {S3D_Town_SneakWalkGuard, REVERB_LIGHT},
    {S3D_Town_SneakRunGuard, REVERB_LIGHT},
    {S3D_Town_LanternCrash, REVERB_LIGHT},
    {S3D_Town_GetupFoot1, REVERB_LIGHT},
    {S3D_Town_GetupFoot2, REVERB_LIGHT},
    {S3D_Town_GetupHand, REVERB_LIGHT},
    {S3D_Town_GetupLantern, REVERB_LIGHT},
    {S3D_Town_GetupSlideKnee, REVERB_LIGHT},
    {S3D_Town_TavernSneakAmb, REVERB_LIGHT},
    {S3D_Town_MansionSneakAmb, REVERB_LIGHT},
    {S3D_Town_ChurchSneakAmb, REVERB_LIGHT},
    {S3D_Town_JailSneakAmb, REVERB_LIGHT},
    // The tavern: the crowd's loops and the props wet.
    {S3D_Tavern_TavAmbMen, REVERB_WET},
    {S3D_Tavern_TavAmbWomen, REVERB_WET},
    {S3D_Tavern_TavAmbMenLaugh, REVERB_WET},
    {S3D_Tavern_TavAmbWomenLaugh, REVERB_WET},
    {S3D_Tavern_Bottle, REVERB_WET},
    {S3D_Tavern_Chair, REVERB_WET},
    {S3D_Tavern_Cough, REVERB_WET},
};

static float Reverb3DFor(int script) {
    for (const ScriptReverb3D& row : s_reverb3DScripts) {
        if (row.script == script) {
            return row.send;
        }
    }
    return 0.0f;
}

// A generator of its own, so that choosing a bird's height never takes a number from the game's (g_audioRandomSeed
// and rand): a seeded run plays the same with or without the headphone audio.
static unsigned int s_elevationRandom = 0x2545f491u;

static float NextElevationFraction() {
    s_elevationRandom ^= s_elevationRandom << 13;
    s_elevationRandom ^= s_elevationRandom >> 17;
    s_elevationRandom ^= s_elevationRandom << 5;
    return (float)(s_elevationRandom >> 8) * (1.0f / 16777216.0f);
}
#endif

Sound3D::Sound3D() {
    m_hasParams = false;
    m_data = NULL;
    m_sample = -1;
    m_stream = -1;
    m_params.Reset();
    m_paused = false;
    m_playing = false;
    m_playTime = 0.0f;
    m_initialised = false;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    m_hasElevation = false;
    m_elevation = 0.0f;
    m_reverbSend = 0.0f;
#endif
}

Sound3D::~Sound3D() {
    Clear();
}

bool Sound3D::OpenSample() {
    if (!GetAudioSystem().IsInitialised()) {
        return false;
    }
    if (m_data->GetData(m_params.variant) == NULL) {
        return false;
    }
    m_sample = g_audioSystem.m_driver->Open(AVT_Sample3D, m_data->GetData(m_params.variant),
                                            m_data->GetDataSize(m_params.variant), false);
    return m_sample != -1;
}

NiPoint3 Sound3D::GetPlacement(int positionType, float distance) {
    if (GetAudioSystem().GetListener() == NULL) {
        return NiPoint3(0.0f, 0.0f, 0.0f);
    }
    NiPoint3 listener;
    GetAudioSystem().GetListener()->GetPosition(&listener);
    float x;
    float y;
    switch (positionType) {
    case PT_Random:
        return GetPlacement(RandomBelow(&g_audioRandomSeed, PT_Rears - PT_All + 1) + PT_All, distance);
    case PT_All:
        x = 0.0f;
        y = 0.0f;
        break;
    case PT_Front:
        x = 0.0f;
        y = 1.0f;
        break;
    case PT_Back:
        x = 0.0f;
        y = -1.0f;
        break;
    case PT_BackLeft:
        x = -1.0f;
        y = -1.0f;
        break;
    case PT_BackRight:
        x = 1.0f;
        y = -1.0f;
        break;
    case PT_Left:
        x = -1.0f;
        y = 0.0f;
        break;
    case PT_Right:
        x = 1.0f;
        y = 0.0f;
        break;
    case PT_FrontLeft:
        x = -1.0f;
        y = 1.0f;
        break;
    case PT_FrontRight:
        x = 1.0f;
        y = 1.0f;
        break;
    case PT_Rears:
        return GetPlacement(RandomBelow(&g_audioRandomSeed, PT_Left - PT_Back) + PT_Back, distance);
    default:
        return listener;
    }
    NiPoint3 offset(x * distance, y * distance, 0.0f * distance);
    return NiPoint3(listener.x + offset.x, listener.y + offset.y, listener.z + offset.z);
}

void Sound3D::Update(float elapsed) {
    if (IsPaused()) {
        return;
    }
    m_params.settings.lastPosition = m_params.settings.position;
    UpdateDelay(elapsed);
    FollowNode();
    UpdateVelocity(elapsed);
    UpdateVolume();
}

bool Sound3D::SetParams(const void* params) {
    if (m_hasParams) {
        return AudioError("Sound object is already initialized");
    }
    m_params = *static_cast<const Sound3DParams*>(params);
    m_hasParams = true;
    return true;
}

void Sound3D::Clear() {
    Shutdown();
    m_hasParams = false;
    m_data = NULL;
    m_sample = -1;
    m_stream = -1;
    m_params.Reset();
    m_paused = false;
    m_playing = false;
    m_playTime = 0.0f;
    m_initialised = false;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    m_hasElevation = false;
    m_reverbSend = 0.0f;
#endif
}

void Sound3D::Destroy() {
    if (IsInitialised()) {
        Clear();
        g_sound3DPool.Release(this);
    }
}

bool Sound3D::Init(const char* name) {
#ifdef PIRATES_BUGFIX
    // A file played from memory has sound id -2: the original read the define before the table.
    SoundDefine* define = g_audioSystem.GetSoundDefine(m_params.soundId);
    bool compressed = define != NULL && define->compressed;
#else
    bool compressed = g_audioSystem.m_soundDefines[m_params.soundId].compressed;
#endif
    if (compressed || !GetAudioSystem().IsInitialised()) {
        return false;
    }
    if (IsInitialised()) {
        return true;
    }
    return Open(name);
}

bool Sound3D::Open(const char* name) {
    char fileName[MAX_PATH];
    if (g_audioSystem.m_stats.m_useAltVoiceLimit) {
        if (g_audioSystem.m_stats.m_count3D + g_audioSystem.m_stats.m_streams3D >=
            g_audioSystem.m_settings.m_altVoiceLimit) {
            g_audioSystem.StealVoice3D(this);
        }
    } else if (g_audioSystem.m_stats.m_count3D + g_audioSystem.m_stats.m_streams3D >=
               g_audioSystem.m_settings.m_voiceLimit) {
        g_audioSystem.StealVoice3D(this);
    }
    if (name == NULL) {
        strcpy(fileName, g_audioSystem.GetSoundDefine(m_params.soundId)->filename);
    } else {
        strcpy(fileName, name);
    }
    if (m_params.variant == -2) {
        m_params.variant = RandomBelow(&g_audioRandomSeed, CountSoundVariants(fileName));
    } else if (m_params.variant == -1) {
        m_params.variant = 0;
    }
    m_data = g_audioSystem.AcquireSoundData(m_params.soundId, &m_params.variant);
    if (m_data == NULL) {
#if defined(PIRATES_MODERN)
        GoldMusicLog("s3d-fail", "why=nodata id=%d file=%s variant=%d", m_params.soundId, fileName, m_params.variant);
#endif
        return false;
    }
    if (m_data->IsStreamed()) {
        m_stream = m_data->m_stream;
        m_params.streamed = true;
    } else {
        m_params.streamed = false;
    }
    if (!m_params.streamed && !OpenSample()) {
#if defined(PIRATES_MODERN)
        GoldMusicLog("s3d-fail", "why=sample id=%d file=%s variant=%d", m_params.soundId, fileName, m_params.variant);
#endif
        return false;
    }
#if defined(PIRATES_MODERN) && (defined(PIRATES_LINUX) || defined(PIRATES_MACOS))
    // For audio-levels.log; a stream is named by the mixer when it opens.
    if (!m_params.streamed) {
        g_audioSystem.m_driver->SetDebugName(GetDriverType(), GetDriverHandle(), fileName);
    }
#endif
    Sound3DSettings& settings = m_params.settings;
    g_audioSystem.m_driver->GetPlaybackRate(GetDriverType(), GetDriverHandle(), &settings.baseRate);
    g_audioSystem.AddSound3D(this);
    ApplyScript();
    // The driver starts at volume 0; Update applies the volume.
    float volume = settings.volume;
    SetPitch(settings.pitch);
    SetPosition3D(settings.position);
    SetSpeed(settings.speed);
    SetDistances(settings.minDistance, settings.maxDistance);
    SetCone(settings.coneInner, settings.coneOuter, settings.coneOuterVolume);
    SetOrientation(settings.front, settings.up);
    SetVolume(0.0f, false);
    settings.volume = volume;
    m_initialised = true;
    return true;
}

float Sound3D::GetListenerDistanceSquared() {
    NiPoint3 listener;
    GetAudioSystem().GetListener()->GetPosition(&listener);
    float z = m_params.settings.position.z - listener.z;
    float y = m_params.settings.position.y - listener.y;
    float x = m_params.settings.position.x - listener.x;
    float distance = x * x + y * y + z * z;
    if (distance < 0.0f) {
        distance *= -1.0f;
    }
    return distance;
}

bool Sound3D::Shutdown() {
    if (!GetAudioSystem().IsInitialised() || !m_initialised) {
        return false;
    }
    g_audioSystem.m_driver->Close(GetDriverType(), GetDriverHandle());
    g_audioSystem.ReleaseSoundData(m_params.soundId, m_data);
    g_audioSystem.RemoveSound3D(this);
    m_initialised = false;
    return true;
}

bool Sound3D::Play() {
    m_playTime = GetAudioSystem().GetTime();
    if (IsPaused()) {
        g_audioSystem.m_driver->SetPaused(GetDriverType(), GetDriverHandle(), false);
        m_paused = false;
        m_playing = true;
        return true;
    }
    if (!IsInitialised()) {
        return Init(NULL);
    }
    if (m_data == NULL) {
        return AudioError("Cannot play sound, buffer and/or handle is NULL.");
    }
    if (!IsPlaying()) {
        if (m_params.loopCount != 0) {
            SetLoop(true, m_params.loopCount);
        }
        g_audioSystem.m_driver->Play(GetDriverType(), GetDriverHandle());
        m_paused = false;
        m_playing = true;
    }
    return true;
}

bool Sound3D::Halt() {
    if (IsPlaying() || IsPaused()) {
        if (m_data == NULL) {
            return AudioError("Cannot play sound, buffer and/or handle is NULL.");
        }
        g_audioSystem.m_driver->Pause(GetDriverType(), GetDriverHandle());
    }
    return true;
}

bool Sound3D::Pause() {
    if (!GetAudioSystem().IsInitialised() || !IsPlaying() || IsPaused()) {
        return false;
    }
    g_audioSystem.m_driver->SetPaused(GetDriverType(), GetDriverHandle(), true);
    m_paused = true;
    return true;
}

bool Sound3D::Restart() {
    if (!GetAudioSystem().IsInitialised()) {
        return false;
    }
    g_audioSystem.m_driver->Restart(GetDriverType(), GetDriverHandle());
    m_paused = false;
    m_playing = true;
    return true;
}

bool Sound3D::ServiceStream() {
    if (m_params.streamed) {
        return g_audioSystem.m_driver->ServiceStream(AVT_Stream3D, m_stream);
    }
    return Pause();
}

void Sound3D::Stop(bool finished) {
    m_params.finished = finished;
    if (finished && m_params.streamed && m_data != NULL) {
        m_data->Release();
        m_data->m_memory.unloadPending = true;
    }
}

void Sound3D::OnEnd() {
    m_playing = false;
    m_params.endTime = GetAudioSystem().GetTime();
    if (!IsFinished() && (m_params.script == NULL || !m_params.script->looping)) {
        Stop(true);
    }
}

bool Sound3D::IsPlaying() {
    if ((!m_params.streamed && m_data != NULL && m_data->GetData(m_params.variant) != NULL && m_playing) ||
        (m_params.streamed && m_playing)) {
        return true;
    }
    return false;
}

bool Sound3D::IsPaused() {
    return m_paused;
}

bool Sound3D::IsLooping() {
    return m_params.loopCount != 0;
}

bool Sound3D::SetLoop(bool loop, int count) {
    int loops = count;
    if (!loop || count == 0) {
        loops = 1;
    } else if (count == -1) {
        loops = 0;
    }
    m_params.loopCount = count;
    return g_audioSystem.m_driver->SetLoopCount(GetDriverType(), GetDriverHandle(), loops);
}

bool Sound3D::GetParams(void* params) {
    *static_cast<Sound3DParams*>(params) = m_params;
    return true;
}

bool Sound3D::SetSettings(const void* settings) {
    const Sound3DSettings* from = static_cast<const Sound3DSettings*>(settings);
    m_params.settings = *from;
    SetPitch(from->pitch);
    SetPosition3D(from->position);
    SetSpeed(from->speed);
    SetDistances(from->minDistance, from->maxDistance);
    SetCone(from->coneInner, m_params.settings.coneOuter, m_params.settings.coneOuterVolume);
    SetOrientation(from->front, from->up);
    SetVolume(from->volume, false);
    return true;
}

bool Sound3D::GetSettings(void* settings) {
    *static_cast<Sound3DSettings*>(settings) = m_params.settings;
    return true;
}

DWORD Sound3D::GetDataSize() {
    if (m_data == NULL) {
        return 0;
    }
    return m_data->GetDataSize(m_params.variant);
}

bool Sound3D::SetVolume(float volume, bool fix) {
    if (fix) {
        m_params.flags |= SPF_Volume;
    }
    if (volume < 0.0f) {
        m_params.settings.volume = 0.0f;
    } else if (volume > 1.0f) {
        m_params.settings.volume = 1.0f;
    } else {
        m_params.settings.volume = volume;
    }
    UpdateVolume();
    return true;
}

bool Sound3D::GetVolume(float* volume) {
    *volume = m_params.settings.volume;
    return true;
}

// Full volume within minDistance, silent beyond maxDistance; between, the volume less the fraction of the way in
// squared distances.
float Sound3D::GetMixVolume() {
    Sound3DSettings& settings = m_params.settings;
    float distance = GetListenerDistanceSquared();
    float minDistance = settings.minDistance * settings.minDistance;
    float maxDistance = settings.maxDistance * settings.maxDistance;
    float volume;
    if (distance > maxDistance) {
        volume = 0.0f;
    } else if (distance > minDistance && maxDistance - minDistance != 0.0f) {
        volume = settings.volume - (distance - minDistance) / (maxDistance - minDistance);
    } else {
        volume = settings.volume;
    }
    if (m_params.script != NULL) {
        int channel = m_params.script->soundType;
        if (channel >= 0 && channel < g_audioSystem.m_channelCount) {
            VolumeChannel* level = &g_audioSystem.m_channels[channel];
            if (level != NULL) {
                return volume * (level->GetVolume() * settings.volumeScale);
            }
        }
    }
    return volume * (1.0f * settings.volumeScale);
}

void Sound3D::UpdateVolume() {
    g_audioSystem.m_driver->SetVolume(GetDriverType(), GetDriverHandle(), GetMixVolume(), false);
}

void Sound3D::SetScript3D(Script3D* script) {
    m_params.script = script;
}

Script3D* Sound3D::GetScript3D() {
    return m_params.script;
}

void Sound3D::ApplyScript() {
    if (m_params.script != NULL) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        // Before the placement: a sound the caller placed (the wake, the sails, the reef) gets its elevation by id too.
        m_hasElevation = false;
        m_reverbSend = 0.0f;
        if (g_headphoneAudio != HEADPHONE_AUDIO_Off) {
            m_reverbSend = Reverb3DFor(m_params.script->id);
            for (const ScriptElevation& row : s_scriptElevations) {
                if (row.script == m_params.script->id) {
                    m_hasElevation = true;
                    m_elevation = row.minDegrees + (row.maxDegrees - row.minDegrees) * NextElevationFraction();
                    break;
                }
            }
        }
#endif
        RandomizePlacement();
        RandomizeDistances();
        RandomizeVolume();
        RandomizePitch();
    }
}

void Sound3D::UpdateDelay(float elapsed) {
    if (m_params.script == NULL || IsFinished()) {
        return;
    }
    if (m_params.endTime != 0.0f) {
        g_audioSystem.m_driver->Close(GetDriverType(), GetDriverHandle());
        m_params.variant = RandomBelow(&g_audioRandomSeed, m_data->m_memory.variantCount);
        if (m_params.streamed) {
            m_stream = g_audioSystem.m_driver->Open(AVT_Stream3D, m_data->GetData(m_params.variant),
                                                    m_data->GetDataSize(m_params.variant), false);
        } else {
            m_sample = g_audioSystem.m_driver->Open(AVT_Sample3D, m_data->GetData(m_params.variant),
                                                    m_data->GetDataSize(m_params.variant), false);
        }
        Script3D* script = m_params.script;
        if (script->maxTimeDelay != -1 && script->minTimeDelay != -1) {
            m_params.nextPlayTime =
                ((float)RandomBelow(&g_audioRandomSeed, script->maxTimeDelay - script->minTimeDelay) +
                 script->minTimeDelay) * 0.001f + m_params.endTime;
            ApplyScript();
        } else {
            m_params.nextPlayTime = m_params.endTime;
        }
#ifdef PIRATES_MODERN
        // Miles 9.x's AIL_set_sample_file runs AIL_init_sample: the new voice is 2D, at full volume, with no distances.
        // 6.6's kept the voice's settings. Played below before this frame's FollowNode / UpdateVolume, it popped a
        // distant sound (a fort's cannon, a port's ambience) at full volume for a mixer fragment. Its own settings
        // first, as Open does.
        SetPitch(m_params.settings.pitch);
        SetPosition3D(m_params.settings.position);
        SetDistances(m_params.settings.minDistance, m_params.settings.maxDistance);
        SetCone(m_params.settings.coneInner, m_params.settings.coneOuter, m_params.settings.coneOuterVolume);
        SetOrientation(m_params.settings.front, m_params.settings.up);
        UpdateVolume();
#endif
        m_params.endTime = 0.0f;
    }
    if (m_params.nextPlayTime != 0.0f && GetAudioSystem().GetTime() > m_params.nextPlayTime) {
        m_params.nextPlayTime = 0.0f;
        if (!g_audioSystem.m_settings.m_paused) {
            Play();
        }
    }
    Move(elapsed);
}

void Sound3D::RandomizeVolume() {
    if (!HasFlags(SPF_Volume)) {
        Script3D* script = m_params.script;
        m_params.settings.volume =
            (script->minVolume + RandomBelow(&g_audioRandomSeed, script->maxVolume - script->minVolume)) * 0.01f;
    }
}

void Sound3D::RandomizePitch() {
    if (!HasFlags(SPF_Pitch)) {
        Script3D* script = m_params.script;
        SetPitch(script->pitchChangeDown +
                 RandomBelow(&g_audioRandomSeed, script->pitchChangeUp - script->pitchChangeDown));
    }
}

void Sound3D::RandomizePlacement() {
    if (HasFlags(SPF_Position)) {
        return;
    }
    Script3D* script = m_params.script;
    int distance = script->minDistFromListener +
                   RandomBelow(&g_audioRandomSeed, script->maxDistFromListener - script->minDistFromListener);
    int speed = script->minVelocity + RandomBelow(&g_audioRandomSeed, script->maxVelocity - script->minVelocity);
    NiPoint3 start = GetPlacement(script->startPosition, (float)distance);
    NiPoint3 end = GetPlacement(script->endPosition, (float)distance);
    NiPoint3 direction = end - start;
    direction.Unitize();
    if (GetAudioSystem().GetListener() != NULL) {
        NiPoint3 listener;
        GetAudioSystem().GetListener()->GetPosition(&listener);
        m_params.settings.listenerOffset = start - listener;
    } else {
        m_params.settings.listenerOffset = NiPoint3(0.0f, 0.0f, 0.0f);
    }
    SetPosition3D(start);
    SetSpeed((float)speed);
    SetOrientation(direction, NiPoint3(0.0f, 0.0f, 1.0f));
}

void Sound3D::Move(float elapsed) {
    if (HasFlags(SPF_Position)) {
        return;
    }
    Sound3DSettings& settings = m_params.settings;
    NiPoint3 velocity(settings.speed * settings.front.x, settings.speed * settings.front.y,
                      settings.speed * settings.front.z);
    NiPoint3 position;
    if (GetAudioSystem().GetListener() != NULL) {
        settings.listenerOffset += velocity * elapsed;
        NiPoint3 listener;
        GetAudioSystem().GetListener()->GetPosition(&listener);
        position = listener + settings.listenerOffset;
    } else {
        position = settings.position + velocity * elapsed;
    }
    SetPosition3D(position);
}

void Sound3D::RandomizeDistances() {
    if (HasFlags(SPF_Distances)) {
        return;
    }
    Script3D* script = m_params.script;
    m_params.settings.minDistance =
        (float)(script->minDistForMaxVolume +
                RandomBelow(&g_audioRandomSeed, script->maxDistForMaxVolume - script->minDistForMaxVolume));
    float maxDistance =
        (float)(script->minCutoffDistance +
                RandomBelow(&g_audioRandomSeed, script->maxCutoffDistance - script->minCutoffDistance));
    m_params.settings.maxDistance = maxDistance;
    SetDistances(m_params.settings.minDistance, maxDistance);
}

int Sound3D::GetFadeState() {
    return m_params.settings.fade.state;
}

float Sound3D::UpdateFade(float time) {
    return m_params.settings.fade.Update(time);
}

bool Sound3D::FadeOut(float time, float start, float paused, float level) {
    SoundFade& fade = m_params.settings.fade;
    if (level == -1.0f) {
        level = m_params.settings.volume;
    }
    if (start == -1.0f) {
        start = GetAudioSystem().GetTime();
    }
    fade.start = start;
    fade.duration = time;
    fade.paused = paused;
    fade.state = SoundFade::SFS_Out;
    fade.current = level;
    fade.from = level;
    fade.to = 0.0f;
    fade.sound = this;
    return true;
}

bool Sound3D::FadeIn(float time, float start, float paused, float level) {
    SoundFade& fade = m_params.settings.fade;
    if (level == -1.0f) {
        level = m_params.settings.volume;
    }
    if (start == -1.0f) {
        start = GetAudioSystem().GetTime();
    }
    fade.start = start;
    fade.duration = time;
    fade.current = 0.0f;
    fade.from = 0.0f;
    fade.state = SoundFade::SFS_In;
    fade.to = level;
    fade.paused = paused;
    fade.sound = this;
    return true;
}

bool Sound3D::SetPitch(int pitch) {
    int rate = m_params.settings.baseRate + pitch;
    m_params.settings.pitch = pitch;
    g_audioSystem.m_driver->SetPlaybackRate(GetDriverType(), GetDriverHandle(), rate);
    return true;
}

bool Sound3D::GetPitch(int* pitch) {
    *pitch = m_params.settings.pitch;
    return true;
}

bool Sound3D::GetBaseRate(int* rate) {
    *rate = m_params.settings.baseRate;
    return true;
}

float Sound3D::GetVolumeScale() {
    return m_params.settings.volumeScale;
}

void Sound3D::SetVolumeScale(float scale) {
    m_params.settings.volumeScale = scale;
}

float Sound3D::GetPriority() {
    if (IsPlaying()) {
        return 0.0f;
    }
    return m_playTime;
}

bool Sound3D::SetPosition3D(const NiPoint3& position) {
    m_params.settings.position = position;
    g_audioSystem.m_driver->SetPosition3D(GetDriverType(), GetDriverHandle(), position);
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (m_hasElevation) {
        g_audioSystem.m_driver->SetElevation3D(GetDriverType(), GetDriverHandle(), m_elevation);
    }
    if (m_reverbSend > 0.0f) {
        // Set again with every position: a loaded sample starts with none.
        g_audioSystem.m_driver->SetReverbSend(GetDriverType(), GetDriverHandle(), m_reverbSend);
    }
#endif
    return true;
}

bool Sound3D::GetPosition3D(NiPoint3* position) {
    *position = m_params.settings.position;
    return true;
}

void Sound3D::FollowNode() {
    if (m_params.node != NULL) {
        SetPosition3D(m_params.node->GetWorldTranslate());
    }
}

bool Sound3D::SetSpeed(float speed) {
    m_params.settings.speed = speed;
    return true;
}

bool Sound3D::GetSpeed(float* speed) {
    *speed = m_params.settings.speed;
    return true;
}

void Sound3D::UpdateVelocity(float elapsed) {
    if (!HasFlags(SPF_Position)) {
        return;
    }
#ifdef PIRATES_BUGFIX
    // Two updates within one millisecond: the original divided by zero, a NaN velocity for a still sound and an
    // infinite one for a moving one, which Miles' Doppler turns into four times the pitch. The last velocity stands.
    if (elapsed <= 0.0f) {
        return;
    }
#endif
    Sound3DSettings& settings = m_params.settings;
    NiPoint3 moved = settings.position - settings.lastPosition;
    float perMillisecond = 1.0f / (elapsed * 1000.0f);
    g_audioSystem.m_driver->SetVelocity(GetDriverType(), GetDriverHandle(), moved * perMillisecond);
}

bool Sound3D::SetDistances(float minDistance, float maxDistance) {
    if (maxDistance != -1.0f) {
        m_params.settings.maxDistance = maxDistance;
    }
    if (minDistance != -1.0f) {
        m_params.settings.minDistance = minDistance;
    }
    g_audioSystem.m_driver->SetDistances(GetDriverType(), GetDriverHandle(), m_params.settings.minDistance,
                                         m_params.settings.maxDistance);
    return true;
}

bool Sound3D::GetDistances(float* maxDistance, float* minDistance) {
    *maxDistance = m_params.settings.maxDistance;
    *minDistance = m_params.settings.minDistance;
    return true;
}

bool Sound3D::SetCone(int inner, int outer, float outerVolume) {
    if (inner != -1.0f) {
        m_params.settings.coneInner = inner;
    }
    if (outer != -1.0f) {
        m_params.settings.coneOuter = outer;
    }
    if (outerVolume != -1.0f) {
        m_params.settings.coneOuterVolume = outerVolume;
    }
    g_audioSystem.m_driver->SetCone(GetDriverType(), GetDriverHandle(), m_params.settings.coneInner,
                                    m_params.settings.coneOuter, m_params.settings.coneOuterVolume);
    return true;
}

bool Sound3D::GetCone(int* inner, int* outer, float* outerVolume) {
    *inner = m_params.settings.coneInner;
    *outer = m_params.settings.coneOuter;
    *outerVolume = m_params.settings.coneOuterVolume;
    return true;
}

bool Sound3D::SetOrientation(const NiPoint3& front, const NiPoint3& up) {
    m_params.settings.front = front;
    m_params.settings.up = up;
    g_audioSystem.m_driver->SetOrientation(GetDriverType(), GetDriverHandle(), m_params.settings.front, up);
    return true;
}

bool Sound3D::GetOrientation(NiPoint3* front, NiPoint3* up) {
    *front = m_params.settings.front;
    *up = m_params.settings.up;
    return true;
}

int Sound3D::GetPosition() {
    U32 position;
    g_audioSystem.m_driver->GetPosition(GetDriverType(), GetDriverHandle(), &position);
    return position;
}

bool Sound3D::SetPosition(int position) {
    return g_audioSystem.m_driver->SetPosition(GetDriverType(), GetDriverHandle(), position);
}

bool Sound3D::GetVolumeFlag() {
    return m_params.volumeFlag;
}

void Sound3D::SetVolumeFlag(bool value) {
    m_params.volumeFlag = value;
}

bool Sound3D::HasFlags(int flags) {
    return (m_params.flags & flags) != 0;
}

void Sound3D::AddFlags(int flags) {
    m_params.flags |= flags;
}

void Sound3D::RemoveFlags(int flags) {
    m_params.flags &= ~flags;
}

// Also by distance: a sound beyond its maximum distance matters less, a nearer one more.
bool Sound3DLess::operator()(Sound3D* a, Sound3D* b) const {
    int order = 0;
    if (a->m_params.priority < b->m_params.priority) {
        order = -1;
    } else if (a->m_params.priority > b->m_params.priority) {
        order = 1;
    }
    if (a->IsPlaying()) {
        order++;
    }
    if (b->IsPlaying()) {
        order--;
    }
    if (a->GetPriority() < b->GetPriority()) {
        order--;
    } else if (a->GetPriority() > b->GetPriority()) {
        order++;
    }
#ifdef PIRATES_BUGFIX
    // The original calls GetPosition on a NULL listener (it drops what GetListener returns): a crash whenever the 3D
    // voices run out.
    AudioListener* listener = GetAudioSystem().GetListener();
#else
    AudioListener* listener = NULL;
    GetAudioSystem().GetListener();
#endif
    NiPoint3 listenerPosition;
    listener->GetPosition(&listenerPosition);
    NiPoint3 positionA;
    a->GetPosition3D(&positionA);
    NiPoint3 positionB;
    b->GetPosition3D(&positionB);
    float distanceA = (listenerPosition - positionA).Length();
    float distanceB = (listenerPosition - positionB).Length();
    float maxDistance;
    float minDistance;
    a->GetDistances(&maxDistance, &minDistance);
    if (!(distanceA < maxDistance)) {
        order -= 2;
    }
    b->GetDistances(&maxDistance, &minDistance);
    if (!(distanceB < maxDistance)) {
        order += 2;
    }
    if (distanceA > distanceB) {
        order--;
    } else {
        order++;
    }
    return order < 0;
}

bool Sound3D::IsFinished() {
    return m_params.finished;
}

bool Sound3D::IsInitialised() {
    return m_initialised;
}

bool Sound3D::HasParams() {
    return m_hasParams;
}

int Sound3D::GetSoundId() {
    return m_params.soundId;
}

bool Sound3D::IsStreamed() {
    return m_params.streamed;
}
