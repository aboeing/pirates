#include "audio/AudioControl.h"

#include <NiCamera.h>
#include <NiNode.h>
#include <windows.h>

#include "audio/AudioManager.h"
#include "audio/AudioScripts.h"
#include "audio/GameAudio.h"
#include "audio/GoldMusic.h"
#include "game/GameGlobals.h"
#include "game/ShipSpawn.h"
#include "render/SceneModel.h"
#include "sailing/GameModels.h"
#include "sailing/MoveShip.h"
#include "sneak/SneakState.h"
#include "terrain/LandscapeConfig.h"

enum {
    MUSIC_START_TIMEOUT_MS = 5000,
    SURF_INTERVAL_MS = 250,
    LANDMARK_SOUND_RANGE = 5000,
    SNEAK_GUARD_INTERVAL_MS = 5000,
    SNEAK_GUARD_DEPTH = 9,
    SNEAK_FLOOD_UNREACHED = 0xff,
    SHIP_WAKE_PITCH_DROP = 22000,  // Hz below the wake's base rate at a standstill
    SNEAK_MUSIC_CUE_COUNT = 3,
};

static const MusicCue s_sneakMusicCues[SNEAK_MUSIC_CUE_COUNT] = {
    { S2D_Town_Sneak_Level1_Music, SND_Sneak_Level1, true },
    { S2D_Town_Sneak_Level2_Music, SND_Sneak_Level2, true },
    { S2D_Town_Sneak_Level3_Music, SND_Sneak_Level3, true },
};

#ifdef PIRATES_BUGFIX
// g_surfTimer, g_sneakGuardTimer and g_sneakMusicTimer count the time since they were reset. The original adds
// GetElapsedTimeMs (the time since the game's first call) every frame as if it were the frame's time, so each passes
// its limit on the frame after a reset: the sneak music loses its 5 s hold between calm and alert. They add the
// frame's time instead: the time since the last update, kept per timer.
static unsigned int s_surfTimerUpdateMs;
static unsigned int s_sneakGuardTimerUpdateMs;
static unsigned int s_sneakMusicTimerUpdateMs;

// The milliseconds since the last call for this timer.
static inline unsigned int TimerStepMs(unsigned int* lastUpdateMs) {
#ifdef PIRATES_MODERN
    // Whole ms of the exact clock: the steps of a truncated monotonic clock add up to its time, so no fraction is
    // lost; the timers are thresholds of seconds.
    unsigned int now = (unsigned int)GetElapsedTimeMs();
#else
    unsigned int now = GetElapsedTimeMs();
#endif
    unsigned int step = now - *lastUpdateMs;
    *lastUpdateMs = now;
    return step;
}
#endif

// Where the landing party's sounds are: its leader, at ground level -10 when its height is not known.
static __forceinline NiPoint3 GetLandingPartySoundPosition() {
    int z = g_landingParty.groundHeight[0];
    if (z == 0) {
        z = -10;
    }
    return NiPoint3((float)(g_landingParty.xPosHi[0] / 1000), (float)(g_landingParty.yPosHi[0] / 1000),
                    (float)z);
}

void PrepareMusic(int track, int track2, int variant, int variant2) {
#if defined(PIRATES_MODERN)
    // Game thread: the request as made; the audio thread's side is the AudioManager lines that follow.
    GoldMusicLog("prep-music", "track=%d track2=%d variant=%d variant2=%d", track, track2, variant, variant2);
#endif
    if (track != -1) {
        g_bMusicPlaying = true;
        ForgetSound2D(&g_musicSound);
        g_audioManager.PlayStreamed2D(true, track, -1, -1, -1, variant, &g_musicSound, -1.0f);
    } else {
        g_bMusicPlaying = false;
    }
    if (track2 != -1) {
        g_bMusic2Playing = true;
        ForgetSound2D(&g_music2Sound);
        g_audioManager.QueueMusicTrack(true, track2, 100, &g_music2Sound, variant2);
    } else {
        g_bMusic2Playing = false;
    }
}

void StartPreparedMusic() {
#if defined(PIRATES_MODERN)
    GoldMusicLog("prep-start", "music=%d music2=%d sound=%p sound2=%p", g_bMusicPlaying ? 1 : 0,
                 g_bMusic2Playing ? 1 : 0, (void*)g_musicSound, (void*)g_music2Sound);
#endif
    if (g_bMusicPlaying) {
        g_audioManager.QueueResumeSound(&g_musicSound, false);
    }
    if (g_bMusic2Playing) {
        g_audioManager.QueueResumeSound(&g_music2Sound, false);
    }
    if (!g_bMusicPlaying) {
        return;
    }
    double start = timeGetTime();
    if (g_audioSystem.m_startPosition > 0) {
        return;
    }
    while (g_audioSystem.m_startPosition != -2) {
        double now = timeGetTime();
        if (start + MUSIC_START_TIMEOUT_MS < now) {
            break;
        }
        Sleep(5);
        if (g_audioSystem.m_startPosition > 0) {
            return;
        }
    }
    ReleaseSound2D(&g_musicSound);
    g_bMusicPlaying = false;
}

void StopPreparedMusic(bool music, bool music2, float fadeTime) {
#if defined(PIRATES_MODERN)
    GoldMusicLog("prep-stop", "music=%d music2=%d fade=%.2f playing=%d/%d sound=%p", music ? 1 : 0, music2 ? 1 : 0,
                 fadeTime, g_bMusicPlaying ? 1 : 0, g_bMusic2Playing ? 1 : 0, (void*)g_musicSound);
#endif
    if (g_bMusicPlaying && music) {
        ReleaseSound2D(&g_musicSound);
        g_bMusicPlaying = false;
    }
    if (g_bMusic2Playing && music2) {
        g_bMusic2Playing = false;
        QueueStopAllMusic(fadeTime != -1.0f ? fadeTime : 1.0f);
    } else if (fadeTime != -1.0f) {
        QueueStopAllMusic(fadeTime);
    }
}

void PlayUiSound(int sound) {
    int script;
    switch (sound) {
    case UIS_MoveCursor:
        script = S2D_Generic_IFMoveCursor;
        break;
    case UIS_Select:
    case UIS_Select2:
        script = S2D_Generic_IFSelect;
        break;
    case UIS_Back:
        script = S2D_Generic_IFBack;
        break;
    case UIS_ButtonClick:
        QueuePlayOrResume2D(&g_menuSelectSound, S2D_Generic_IFButtonClick, -1, -1, -1, -1.0f, -1);
        return;
    case UIS_MouseOver:
        QueuePlayOrResume2D(&g_menuHighlightSound, S2D_Generic_IFMouseOver, -1, -1, -1, -1.0f, -1);
        return;
    case UIS_Continue:
        script = S2D_Generic_IFContinue;
        break;
    case UIS_CoinClick:
        script = S2D_Generic_IFCoinClick;
        break;
    case UIS_CoinMouseOver:
        QueuePlayOrResume2D(&g_menuHighlightSound, S2D_Generic_IFCoinMouseOver, -1, -1, -1, -1.0f, -1);
        return;
    case UIS_ParchPopUp:
        script = S2D_Generic_IFParchPopUp;
        break;
    case UIS_BoxPopUp:
        script = S2D_Generic_IFBoxPopUp;
        break;
    case UIS_CheckBoxClick:
        script = S2D_Generic_IFCheckBoxClick;
        break;
    case UIS_CoinClickMany:
        script = S2D_Generic_IFCoinClickMany;
        break;
    case UIS_Error:
        QueuePlayOrResume2D(&g_menuRefusedSound, S2D_Generic_IFError, -1, -1, -1, -1.0f, -1);
        return;
    default:
        return;
    }
    QueuePlaySound2D(script, -1, -1, -1, NULL, -1.0f, -1);
}

void StartSailingSounds() {
    g_audioManager.PushScene(AS_Sailing);
    g_landingPartySound = NULL;
    g_landingPartySoundState = -1;
    g_surfTimer = 0;
#ifdef PIRATES_BUGFIX
#ifdef PIRATES_MODERN
    s_surfTimerUpdateMs = (unsigned int)GetElapsedTimeMs();  // whole ms, as TimerStepMs takes them
#else
    s_surfTimerUpdateMs = GetElapsedTimeMs();
#endif
#endif
    g_townMusicVariant = -1;
    g_prevTownMusicVariant = -1;
    g_bSailsLuffing = false;
    g_bSailsWereLuffing = false;
    g_bPirateHunterMusic = false;
    g_bLandSounds = false;
    ForgetSound3D(&g_unusedSailingSound6C);
    ForgetSound3D(&g_rudderSound);
    ForgetSound3D(&g_unusedSailingSound60);
    ForgetSound3D(&g_landingPartySound);
    ForgetSound2D(&g_stormSound);
    ForgetSound2D(&g_townAmbienceMusic);
    ForgetSound2D(&g_windSound);
    ForgetSound2D(&g_unusedSailingSound3C);
    ForgetSound2D(&g_surfSound);
    ForgetSound3D(&g_shipWakeSound);
    ForgetSound3D(&g_seagullSound);
    ForgetSound3D(&g_windInSailSound);
    ForgetSound2D(&g_hunterGoneCue);
    ForgetSound2D(&g_rumbleSound);
    ForgetSound2D(&g_tradeCoinSound);
    ForgetSound3D(&g_reefSound);
    ForgetSound2D(&g_disembarkSound);
    for (int i = 0; i < LANDMARK_SOUND_COUNT; i++) {
        ForgetSound3D(&g_landmarkSounds[i].sound);
        g_landmarkSounds[i].x = -1;
        g_landmarkSounds[i].y = -1;
    }
    g_audioManager.QueueSetDistanceFactor(0.001f);
    g_audioManager.QueueDopplerFactor(0.0f);
    QueuePlaySound2D(S2D_Sailing_SmoothWind, -1, -1, -1, &g_windSound, -1.0f, -1);
    g_audioManager.SetSound2DVolumeScale(true, S2D_Sailing_SmoothWind, &g_windSound, 0.0f);
    QueuePlaySound2D(S2D_Sailing_OceanWaves, -1, -1, -1, &g_surfSound, -1.0f, -1);
    g_audioManager.SetSound2DVolumeScale(true, S2D_Sailing_OceanWaves, &g_surfSound, 0.0f);
    g_audioManager.QueueSoundGroup(SCAPE_Sailing_Coast, -1, &g_seaAmbience, -1.0f);
    QueuePlaySound3D(S3D_Sailing_ShipWake, NiPoint3(g_ships[0].xPosHi * 0.001f, g_ships[0].yPosHi * 0.001f, 0.0f), -1,
                     -1, -1, -1, &g_shipWakeSound, -1.0f, -1);
    g_audioManager.SetSound3DVolumeScale(true, S3D_Sailing_ShipWake, &g_shipWakeSound, 0.0f);
    QueuePlaySound3D(S3D_Sailing_SeagullSingleAmb, NiPoint3(-1.0f, -1.0f, -1.0f), -1, -1, -1, -1, &g_seagullSound,
                     -1.0f, -1);
    if (g_gameFlags & GF_InLandingParty) {
        StartLandSounds(false);
        g_bLandSounds = true;
    }
    if (g_bOutOfPrison) {
        QueuePlaySound2D(S2D_Sailing_SingSong, -1, -1, -1, &g_hunterGoneCue, -1.0f, -1);
        g_bOutOfPrison = false;
        g_bLeavePortMusicArmed = false;
    }
}

void StopSailingSounds() {
    if (g_gameFlags & GF_InLandingParty) {
        StartSeaSounds(false);
    }
    StopSeaAmbience();
    g_bLandSounds = false;
    g_bLeavePortMusicArmed = true;
    ReleaseSound2D(&g_disembarkSound);
    ReleaseSound2D(&g_stormSound);
    ReleaseSound3D(&g_unusedSailingSound6C);
    ReleaseSound3D(&g_rudderSound);
    ReleaseSound3D(&g_unusedSailingSound60);
    ReleaseSound3D(&g_landingPartySound);
    ReleaseSound2D(&g_windSound);
    ReleaseSound2D(&g_unusedSailingSound3C);
    ReleaseSound2D(&g_surfSound);
    ReleaseSound3D(&g_shipWakeSound);
    ReleaseSound3D(&g_windInSailSound);
    ReleaseSound2D(&g_hunterGoneCue);
    ReleaseSound2D(&g_tradeCoinSound);
    ReleaseSound3D(&g_reefSound);
    QueueStopSound3D(&g_seagullSound, S3D_Sailing_SeagullSingleAmb, 0.25f);
    QueueStopSound2D(&g_rumbleSound, S2D_Sailing_RumbleAmb, 0.25f);
    for (int i = 0; i < LANDMARK_SOUND_COUNT; i++) {
        ReleaseSound3D(&g_landmarkSounds[i].sound);
        g_landmarkSounds[i].x = -1;
        g_landmarkSounds[i].y = -1;
    }
    g_audioManager.AttachListener(true, NULL);
    g_audioSystem.m_listenerMarkers.unused04 = NiPoint3(0.0f, 0.0f, 0.0f);
    g_audioSystem.m_listenerMarkers.unused10 = NiPoint3(0.0f, 0.0f, 0.0f);
    g_audioSystem.m_unused78C = NiPoint3(0.0f, 0.0f, 0.0f);
    g_audioSystem.m_listenerMarkers.visible = false;
    g_audioManager.PopScene(AS_Sailing);
}

void StopSeaAmbience() {
    g_audioManager.StopSoundGroup(true, &g_stormAmbience, -1.0f);
    g_audioManager.StopSoundGroup(true, &g_seaAmbience, -1.0f);
    g_audioManager.StopSoundGroup(true, &g_landAmbience, -1.0f);
    QueueStopSound2D(&g_stormSound, S2D_Sailing_WindStream, 0.5f);
    QueueStopSound2D(&g_windSound, S2D_Sailing_SmoothWind, -1.0f);
    QueueStopSound2D(&g_surfSound, S2D_Sailing_OceanWaves, -1.0f);
    QueueStopSound3D(&g_shipWakeSound, S3D_Sailing_ShipWake, -1.0f);
    QueueStopSound3D(&g_landingPartySound, S3D_Sailing_Walking, -1.0f);
    QueueStopSound3D(&g_windInSailSound, S3D_Sailing_WindInSail, -1.0f);
}

void UpdateSailingSounds(SceneModel* model, int shipSpeed) {
#ifdef PIRATES_BUGFIX
    // Without a model or a camera the surf and the wind below would read these uninitialised.
    NiPoint3 position(0.0f, 0.0f, 0.0f);
    NiPoint3 forward(0.0f, 0.0f, 0.0f);
#else
    NiPoint3 position;
    NiPoint3 forward;
#endif
    if (model != NULL && g_spCamera != NULL) {
        if (g_gameFlags & GF_InLandingParty) {
            position = GetLandingPartySoundPosition();
        } else {
            position = model->GetRoot()->GetTranslate();
        }
        const NiPoint3& camera = g_spCamera->GetTranslate();
        forward = NiPoint3(position.x - camera.x, position.y - camera.y, 0.0f);
        forward.Unitize();
        NiPoint3 up(0.0f, 0.0f, 1.0f);
        g_audioManager.QueueListenerPosition(position);
        g_audioManager.SetListenerTransform(true, forward, -up);
        UpdateStormSounds();
        if (g_audioSystem.m_listenerMarkers.visible) {
            // Markers at the listener, ahead of it, above it and along the model's heading.
            float markerZ = position.z + 50.0f;
            int z = (int)markerZ;
            DrawModelAt(&g_cannonFlashModel, (int)position.x, (int)position.y, z, 0, 0, 0, -1, 0, 900);
            DrawModelAt(&g_cannonFlashModel, (int)(position.x + forward.x * 1000.0f),
                         (int)(position.y + forward.y * 1000.0f), z, 0, 0, 0, -1, 0, 900);
            DrawModelAt(&g_cannonFlashModel, (int)(position.x + up.x * 1000.0f), (int)(position.y + up.y * 1000.0f),
                         (int)(markerZ + up.z * 1000.0f), 0, 0, 0, -1, 0, 900);
            model->GetRoot()->GetWorldRotate().GetCol(0, forward);
            DrawModelAt(&g_cannonFlashModel, (int)(position.x + forward.x * 1000.0f),
                         (int)(position.y + forward.y * 1000.0f), z, 0, 0, 0, -1, 0, 900);
        }
    }
    if (g_gameFlags & GF_InLandingParty) {
        if (g_landingPartySoundState != g_landingParty.animation[0]) {
            if (g_landingPartySoundState == 1) {
                QueueStopSound3D(&g_landingPartySound, S3D_Sailing_Walking, 1.0f);
            } else if (g_landingParty.animation[0] == 1) {
                QueuePlayOrResume3D(&g_landingPartySound, S3D_Sailing_Walking, GetLandingPartySoundPosition(), -1,
                                    -1, -1, -1, -1.0f, -1);
            }
        } else if (g_landingPartySoundState == 1) {
            g_audioManager.SetSound3DPosition(true, S3D_Sailing_Walking, &g_landingPartySound,
                                              GetLandingPartySoundPosition());
        }
        g_landingPartySoundState = g_landingParty.animation[0];
        g_bLandSounds = true;
    } else if (g_bLandSounds) {
        QueueStopSound3D(&g_landingPartySound, S3D_Sailing_Walking, -1.0f);
        g_bLandSounds = false;
    }
#ifdef PIRATES_BUGFIX
    unsigned int surfStepMs = TimerStepMs(&s_surfTimerUpdateMs);
#endif
    if (g_surfTimer > SURF_INTERVAL_MS) {
        g_surfTimer = 0;
        float range = 2000.0f;
        if (!(g_gameFlags & GF_InLandingParty)) {
            range = 3000.0f;
        }
        float nearRange = 750.0f;
        if (!(g_gameFlags & GF_InLandingParty)) {
            nearRange = 300.0f;
        }
        float distance = g_pLandscapeManager->GetSurfDistance(position.x, position.y, range);
        int surfScript = (g_gameFlags & GF_InLandingParty) ? S2D_Sailing_BeachWaves : S2D_Sailing_OceanWaves;
        int volume;
        if (distance < nearRange) {
            volume = 100;
        } else if (distance <= range) {
            volume = (int)((1.0f - (distance - nearRange) / (range - nearRange)) * 100.0f);
        } else {
            volume = 0;
        }
        g_audioManager.SetSoundGroupVolume(true, &g_seaAmbience, volume);
        g_audioManager.SetSound2DVolumeScale(true, surfScript, &g_surfSound, volume * 0.01f);
    } else {
#ifdef PIRATES_BUGFIX
        g_surfTimer += surfStepMs;
#else
        g_surfTimer += GetElapsedTimeMs();
#endif
    }
    NiPoint3 ahead(position.x + forward.x * 1000.0f, position.y + forward.y * 1000.0f,
                   position.z + forward.z * 1000.0f);
    if (shipSpeed != -1) {
        float speed = shipSpeed * 0.001f;
        if (speed < 0.0f) {
            speed = 0.0f;
        } else if (speed > 1.0f) {
            speed = 1.0f;
        }
        int level = (int)(speed * 100.0f);
        if (level < 25) {
            level = 25;
        } else if (level > 100) {
            level = 100;
        }
        float volumeScale = level * 0.01f;
        int pitchShift = (int)(g_shipWakePitchRange * speed) - SHIP_WAKE_PITCH_DROP;
        g_audioManager.SetSound3DPitchShiftAndScale(true, S3D_Sailing_ShipWake, &g_shipWakeSound, pitchShift,
                                                    volumeScale);
        g_audioManager.SetSound3DPosition(true, S3D_Sailing_ShipWake, &g_shipWakeSound, ahead);
    }
    if (g_bSailsLuffing) {
        if (!g_bSailsWereLuffing) {
            QueuePlaySound3D(S3D_Sailing_WindInSail, ahead, -1, -1, -1, -1, &g_windInSailSound, -1.0f, -1);
        } else {
            g_audioManager.SetSound3DPosition(true, S3D_Sailing_WindInSail, &g_windInSailSound, ahead);
        }
    } else if (g_bSailsWereLuffing) {
        QueueStopSound3D(&g_windInSailSound, S3D_Sailing_WindInSail, -1.0f);
    }
    g_bSailsWereLuffing = g_bSailsLuffing;
    int hunter = FindActivePirateHunter();
    if (hunter != -1) {
        if (!g_bPirateHunterMusic) {
            StartPirateHunterMusic(&g_ships[hunter]);
            g_bPirateHunterMusic = true;
        }
    } else if (g_bPirateHunterMusic) {
        QueueStopMusic(S2D_Sailing_PirateHunterMusic, 3.0f);
        g_bPirateHunterMusic = false;
    }
}

// Crossing amidships: the rudder's creak at its own position, the chase-camera script in the close view.
static __forceinline void PlayRudderCrossSound() {
    if (g_gameFlags & GF_CloseView) {
        QueuePlaySound3D(S3D_Sailing_CreakChase, NiPoint3(-1.0f, -1.0f, -1.0f), 40, -200, -1, -1, &g_rudderSound,
                         -1.0f, -1);
    } else {
        QueuePlaySound3D(S3D_Sailing_Creak, NiPoint3(-1.0f, -1.0f, -1.0f), 20, -200, -1, -1, &g_rudderSound, -1.0f, -1);
    }
}

static __forceinline void PlayRudderLeaveSound() {
    if (g_gameFlags & GF_CloseView) {
        QueuePlayOrResume3D(&g_rudderSound, S3D_Sailing_CreakChase, NiPoint3(-1.0f, -1.0f, -1.0f), -1, -1, -1, -1,
                            -1.0f, -1);
    } else {
        QueuePlayOrResume3D(&g_rudderSound, S3D_Sailing_Creak, NiPoint3(-1.0f, -1.0f, -1.0f), -1, -1, -1, -1, -1.0f,
                            -1);
    }
}

void PlayRudderSound(int previous, int rudder) {
    if (rudder > 0) {
        if (previous < 0) {
            PlayRudderCrossSound();
        } else if (previous == 0) {
            PlayRudderLeaveSound();
        }
    } else if (rudder < 0) {
        if (previous > 0) {
            PlayRudderCrossSound();
        } else if (previous == 0) {
            PlayRudderLeaveSound();
        }
    }
}

void UpdateStormSounds() {
    switch (g_flagshipStormLevel) {
    case STORM_Near:
        if (g_stormSoundLevel == STORM_Inside && g_stormSound != NULL) {
            QueueStopSound2D(&g_stormSound, S2D_Sailing_WindStream, 0.5f);
        }
        break;
    case STORM_Inside:
        if (g_stormSoundLevel == STORM_Core) {
            g_audioManager.StopSoundGroup(true, &g_stormAmbience, 2.0f);
        }
        if (g_stormSoundLevel != STORM_Inside) {
            QueuePlayOrResume2D(&g_stormSound, S2D_Sailing_WindStream, -1, -1, -1, 0.5f, -1);
        }
        break;
    case STORM_Core:
        if (g_stormSoundLevel != STORM_Core) {
            g_audioManager.QueueSoundGroup(SCAPE_Sailing_InStorm, -1, &g_stormAmbience, 0.5f);
        }
        break;
    }
    g_stormSoundLevel = g_flagshipStormLevel;
}

void StartPirateHunterMusic(Ship* hunter) {
    QueueStopSound2D(&g_hunterGoneCue, S2D_Sailing_SingSong, 0.0f);
    g_bLeavePortMusicArmed = true;
#ifdef PIRATES_BUGFIX
    // Scene positions are hi / 1000 (StartSailingSounds' ship wind): at hi the sound is put a thousand times too far.
    QueuePlaySound3D(S3D_Sailing_PirateHunter, NiPoint3(hunter->xPosHi * 0.001f, hunter->yPosHi * 0.001f, 0.0f), -1, -1,
                     -1, -1, NULL, -1.0f, -1);
#else
    QueuePlaySound3D(S3D_Sailing_PirateHunter, NiPoint3((float)hunter->xPosHi, (float)hunter->yPosHi, 0.0f), -1, -1, -1,
                     -1, NULL, -1.0f, -1);
#endif
    QueuePlayMusic(S2D_Sailing_PirateHunterMusic, true, 1.0f, false, -1, -1, -1, NULL, -1);
}

void PlayLandmarkSound(Ship* ship, int x, int y) {
    int distance = GetRoughDistanceFromComponents(ship->xPosHi / 1000 - x * 1000, ship->yPosHi / 1000 - y * 1000);
    int found = -1;
    for (int i = 0; i < LANDMARK_SOUND_COUNT; i++) {
        if (g_landmarkSounds[i].x == x && g_landmarkSounds[i].y == y) {
            found = i;
            break;
        }
    }
    if (found != -1 || distance > LANDMARK_SOUND_RANGE) {
        return;
    }
    int slot = -1;
    for (int i = 0; i < LANDMARK_SOUND_COUNT; i++) {
        if (g_landmarkSounds[i].x == -1) {
            slot = i;
            break;
        }
    }
    if (slot == -1) {
        return;
    }
    g_landmarkSounds[slot].x = x;
    g_landmarkSounds[slot].y = y;
    QueuePlaySound3D(S3D_Sailing_Reef, NiPoint3((float)(x * 1000), (float)(y * 1000), 20.0f), -1, -1, -1, -1,
                     &g_landmarkSounds[slot].sound, -1.0f, -1);
}

void StopFarLandmarkSounds(Ship* ship) {
    for (int i = 0; i < LANDMARK_SOUND_COUNT; i++) {
        LandmarkSound& landmark = g_landmarkSounds[i];
        if (landmark.x != -1) {
            int distance = GetRoughDistanceFromComponents(ship->xPosHi / 1000 - landmark.x * 1000,
                                                          ship->yPosHi / 1000 - landmark.y * 1000);
            if (distance > LANDMARK_SOUND_RANGE) {
                ReleaseSound3D(&landmark.sound);
                landmark.x = -1;
                landmark.y = -1;
            }
        }
    }
}

void StartLandSounds(bool stopSeaAmbience) {
    g_audioManager.QueueSoundGroup(SCAPE_Sailing_Land, -1, &g_landAmbience, -1.0f);
    QueueStopSound2D(&g_surfSound, S2D_Sailing_OceanWaves, -1.0f);
    QueueStopSound3D(&g_shipWakeSound, S3D_Sailing_ShipWake, -1.0f);
    QueuePlaySound2D(S2D_Sailing_BeachWaves, -1, -1, -1, &g_surfSound, -1.0f, -1);
    if (stopSeaAmbience) {
        g_audioManager.SetSound2DVolumeScale(true, S2D_Sailing_BeachWaves, &g_surfSound, 1.0f);
        g_audioManager.StopSoundGroup(true, &g_seaAmbience, -1.0f);
    } else {
        g_audioManager.SetSound2DVolumeScale(true, S2D_Sailing_BeachWaves, &g_surfSound, 0.0f);
    }
}

void StartSeaSounds(bool startSeaAmbience) {
    if (startSeaAmbience) {
        g_audioManager.QueueSoundGroup(SCAPE_Sailing_Coast, -1, &g_seaAmbience, -1.0f);
    }
    g_audioManager.StopSoundGroup(true, &g_landAmbience, -1.0f);
    QueueStopSound2D(&g_surfSound, S2D_Sailing_BeachWaves, -1.0f);
    QueuePlaySound2D(S2D_Sailing_OceanWaves, -1, -1, -1, &g_surfSound, -1.0f, -1);
    QueuePlaySound3D(S3D_Sailing_ShipWake, NiPoint3(g_ships[0].xPosHi * 0.001f, g_ships[0].yPosHi * 0.001f, 0.0f), -1,
                     -1, -1, -1, &g_shipWakeSound, -1.0f, -1);
    g_audioManager.SetSound2DVolumeScale(true, S2D_Sailing_OceanWaves, &g_surfSound, 0.0f);
}

void StartSneakSounds() {
    g_sneakAlertMusic = SNM_Calm;
    g_sneakGuardTimer = 0;
    g_sneakMusicTimer = 0;
#ifdef PIRATES_BUGFIX
#ifdef PIRATES_MODERN
    s_sneakGuardTimerUpdateMs = (unsigned int)GetElapsedTimeMs();  // whole ms, as TimerStepMs takes them
#else
    s_sneakGuardTimerUpdateMs = GetElapsedTimeMs();
#endif
    s_sneakMusicTimerUpdateMs = s_sneakGuardTimerUpdateMs;
#endif
    ForgetSound3D(&g_sneakTavernSound);
    ForgetSound3D(&g_unusedSneakSound);
    ForgetSound3D(&g_sneakJailSound);
    ForgetSound3D(&g_sneakMansionSound);
    ForgetSound3D(&g_sneakCrewSound);
    g_sneakCrewSoundPending = true;
    g_audioManager.PushScene(AS_Town);
    g_audioManager.QueueMusicCues(s_sneakMusicCues, SNEAK_MUSIC_CUE_COUNT);
    g_audioManager.QueueSetDistanceFactor(0.001f);
    g_audioManager.QueueDopplerFactor(0.0f);
    QueuePlayMusic(S2D_Town_Sneak_Level1_Music, true, 1.0f, false, -1, -1, -1, NULL, -1);
    g_audioManager.QueueSoundGroup(SCAPE_Town, -1, &g_sneakAmbience, -1.0f);
}

void StopSneakSounds() {
    QueueStopSound3D(&g_sneakTavernSound, -1, -1.0f);
    QueueStopSound3D(&g_unusedSneakSound, -1, -1.0f);
    QueueStopSound3D(&g_sneakJailSound, -1, -1.0f);
    QueueStopSound3D(&g_sneakMansionSound, -1, -1.0f);
    QueueStopSound3D(&g_sneakCrewSound, -1, -1.0f);
    ReleaseSound3D(&g_sneakTavernSound);
    ReleaseSound3D(&g_unusedSneakSound);
    ReleaseSound3D(&g_sneakJailSound);
    ReleaseSound3D(&g_sneakMansionSound);
    ReleaseSound3D(&g_sneakCrewSound);
    QueueStopAllMusic(1.0f);
    g_audioManager.StopSoundGroup(true, &g_sneakAmbience, -1.0f);
    g_audioManager.QueueClearMusicCues();
    g_audioManager.PopScene(AS_Town);
}

void UpdateSneakSounds(SceneModel* playerModel, int cellX, int cellY) {
#ifdef PIRATES_BUGFIX
    unsigned int guardStepMs = TimerStepMs(&s_sneakGuardTimerUpdateMs);
#endif
    if (g_sneakGuardTimer > SNEAK_GUARD_INTERVAL_MS) {
        MeasureGuardSteps(SNEAK_GUARD_DEPTH, cellX, cellY);
    } else {
#ifdef PIRATES_BUGFIX
        g_sneakGuardTimer += guardStepMs;
#else
        g_sneakGuardTimer += GetElapsedTimeMs();
#endif
    }
    UpdateSneakMusic();
    if (playerModel == NULL) {
        return;
    }
    NiPoint3 position = playerModel->GetRoot()->GetWorldTranslate();
    const NiPoint3& camera = g_spCamera->GetWorldTranslate();
    NiPoint3 forward(position.x - camera.x, position.y - camera.y, position.z - camera.z);
    forward.Unitize();
    NiPoint3 up(0.0f, 0.0f, 1.0f);
    g_audioManager.QueueListenerPosition(position);
    g_audioManager.SetListenerTransform(true, forward, -up);
}

void UpdateSneakMusic() {
#ifdef PIRATES_BUGFIX
    unsigned int musicStepMs = TimerStepMs(&s_sneakMusicTimerUpdateMs);
#endif
    if (g_sneakMusicTimer >= SNEAK_GUARD_INTERVAL_MS
        && (g_sneakAlertMusic == SNM_Calm || g_sneakAlertMusic == SNM_GuardsNear)) {
        if (AreGuardsNear()) {
            if (g_sneakAlertMusic == SNM_Calm) {
                g_sneakAlertMusic = SNM_GuardsNear;
            }
        } else if (g_sneakAlertMusic == SNM_GuardsNear) {
            g_sneakAlertMusic = SNM_Calm;
        }
    } else {
#ifdef PIRATES_BUGFIX
        g_sneakMusicTimer += musicStepMs;
#else
        g_sneakMusicTimer += GetElapsedTimeMs();
#endif
    }
    float fadeTime;
    switch (g_sneakAlertMusic) {
    case SNM_Calm:
        if (g_sneakMusicPlaying == SNM_Alarm) {
            fadeTime = 5.0f;
        } else {
            fadeTime = 1.0f;
            if (g_sneakMusicPlaying == SNM_Calm) {
                return;
            }
        }
        QueuePlayMusic(S2D_Town_Sneak_Level1_Music, true, fadeTime, true, -1, -1, -1, NULL, -1);
        g_sneakMusicPlaying = g_sneakAlertMusic;
        g_sneakMusicTimer = 0;
        break;
    case SNM_Alarm:
        if (g_sneakMusicPlaying == SNM_Alarm) {
            return;
        }
        QueuePlayMusic(S2D_Town_Sneak_Level3_Music, true, 1.0f, true, -1, -1, -1, NULL, -1);
        QueuePlaySound2D(S2D_Town_Sneak_Alarm, -1, -1, -1, NULL, -1.0f, -1);
        g_sneakMusicTimer = 0;
        g_sneakMusicPlaying = g_sneakAlertMusic;
        break;
    case SNM_GuardsNear:
        if (g_sneakMusicPlaying == SNM_Alarm) {
            fadeTime = 5.0f;
        } else {
            fadeTime = 1.0f;
            if (g_sneakMusicPlaying == SNM_GuardsNear) {
                return;
            }
        }
        QueuePlayMusic(S2D_Town_Sneak_Level2_Music, true, fadeTime, true, -1, -1, -1, NULL, -1);
        g_sneakMusicPlaying = g_sneakAlertMusic;
        g_sneakMusicTimer = 0;
        break;
    default:
        g_sneakAlertMusic = SNM_Calm;
        break;
    }
}

void FloodGuardSteps(int depth, int x, int y, int steps) {
    if (depth == -1) {
        return;
    }
    if (x < 0 || x >= SNEAK_MAP_SIZE || y < 0 || y >= SNEAK_MAP_SIZE) {
        return;
    }
    if (g_sneakMap[x][y] != SNEAK_CELL_STREET || g_sneakGuardFlood[x][y] < steps) {
        return;
    }
    g_sneakGuardFlood[x][y] = (unsigned char)steps;
    FloodGuardSteps(depth - 1, x - 1, y, steps + 1);
    FloodGuardSteps(depth - 1, x, y + 1, steps + 1);
    FloodGuardSteps(depth - 1, x + 1, y, steps + 1);
    FloodGuardSteps(depth - 1, x, y - 1, steps + 1);
}

void MeasureGuardSteps(int depth, int x, int y) {
    memset(g_sneakGuardFlood, SNEAK_FLOOD_UNREACHED, sizeof(g_sneakGuardFlood));
    memset(g_sneakGuardSteps, -1, sizeof(g_sneakGuardSteps));
    g_sneakGuardTimer = 0;
    FloodGuardSteps(depth, x, y, 0);
    for (int i = SNEAK_PLAYER + 1; i < SNEAK_ACTOR_COUNT; i++) {
        unsigned char steps = g_sneakGuardFlood[SneakCell(g_sneakActors[i].x)][SneakCell(g_sneakActors[i].y)];
        if (steps != SNEAK_FLOOD_UNREACHED) {
            g_sneakGuardSteps[i] = steps;
        }
    }
}

// The guards within the steps of the player.
static __forceinline int CountGuardsWithin(int steps) {
    int count = 0;
    for (int i = SNEAK_PLAYER + 1; i < SNEAK_ACTOR_COUNT; i++) {
        if (g_sneakGuardSteps[i] <= steps && g_sneakGuardSteps[i] != -1) {
            count++;
        }
    }
    return count;
}

bool AreGuardsNear() {
    if (CountGuardsWithin(3) >= 2) {
        return true;
    }
    if (CountGuardsWithin(6) >= 4) {
        return true;
    }
    if (CountGuardsWithin(9) >= 5) {
        return true;
    }
    return false;
}
