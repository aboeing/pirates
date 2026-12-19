#include "scene/PlunderScene.h"

#include <stdlib.h>

#include <NiTexture.h>

#include "audio/AudioControl.h"
#include "audio/GameAudio.h"
#include "audio/GoldMusic.h"
#include "battle/BattleSetup.h"
#include "core/Angles.h"
#include "core/String.h"
#include "game/CityEconomy.h"
#include "game/GameGlobals.h"
#include "game/GameState.h"
#include "game/ShipSpawn.h"
#include "input/Input.h"
#include "render/FrameRender.h"
#include "render/HudDraw.h"
#include "render/InterfaceTexture.h"
#include "render/ModelParts.h"
#include "render/SceneLighting.h"
#include "render/SceneModel.h"
#include "render/SceneModelSetup.h"
#include "render/Sky.h"
#include "render/Water.h"
#include "render/Widescreen.h"
#include "scene/CrewModels.h"

// The scene's models besides the backdrop: two figures (crewmen, the specialist or captain and the player), the prop
// (the loot, the sword, the gold), the camera, and up to three more figures.
enum {
    PM_FIGURE_A = 0,
    PM_FIGURE_B = 1,
    PM_PROP = 2,
    PM_CAMERA = 3,
    PM_EXTRA_A = 4,
    PM_EXTRA_B = 5,
    PM_EXTRA_C = 6,
    PM_COUNT = 7,
};

// The recruits' models (CREWMAN_RECRUIT's indexes).
static const int PLUNDER_RECRUIT_VARIANTS = 3;

static const unsigned int PLUNDER_LOAD_FLAGS = 0;
static const int SCREEN_ID_PLUNDER = SCREEN_WORLD_GLOW | SCREEN_DRAW_SHADOWS;
// The scene's light direction (g_lightDirection): the shadows fall along it.
static const float PLUNDER_SHADOW_X = 1335.0f;
static const float PLUNDER_SHADOW_Y = -591.0f;
static const float PLUNDER_SHADOW_Z = -4044.0f;
static const float PLUNDER_NEAR_PLANE = 0.1f;
static const float PLUNDER_FAR_PLANE = 100000.0f;
static const float PLUNDER_DRAWN_NEAR_PLANE = 50.0f;
static const float PLUNDER_DRAWN_FAR_PLANE = 666.0f;
static const unsigned int PLUNDER_BACKDROP_COLOUR = 0xffffffff;
// The models' animations: the joining scenes play "rec_spec_*", the loot scenes "plunder_screen_boxes" (the treasure
// fleet's chest "throw"), the surrender and the division of the plunder what the scene sets in g_plunderAnimation.
static const int PLUNDER_ANIM_JOIN = 60;
static const int PLUNDER_ANIM_LOOT = 6000;
static const int PLUNDER_ANIM_SURRENDER = 92;       // "surrender_sword_*"
static const int PLUNDER_ANIM_SURRENDER_IDLE = 93;  // "surrender_sword_idle_*"
static const int PLUNDER_ANIM_DIVIDE_ASK = 0;       // "pre_idle"
static const int PLUNDER_ANIM_DIVIDE = 2;           // "action"
static const int PLUNDER_ANIM_DIVIDE_IDLE = 3;      // "idle"
// The backdrops of the time of day (g_timeOfDay, hhmm): day from 10:00, sunset from 15:00, night from 20:30 (to
// 10:00).
static const int PLUNDER_DAY_FROM = 1000;
static const int PLUNDER_SUNSET_FROM = 1500;
static const int PLUNDER_NIGHT_FROM = 2030;
static const int SPECIALIST_KIND_COUNT = 8;

// By the scene; past PS_LAND_BATTLE the backdrops go by the time of day (below) and the table is not read for them,
// except the divide-plunder scenes'.
static const char* s_plunderBackdrops[PS_COUNT] = {
    "plunder_background.dds", "plunder_s_background.dds", "plunder_n_background.dds",
    "plunder_background02.dds", "plunder_s_background02.dds", "plunder_n_background02.dds",
    "pl_ramparts01.dds", "pl_land_battle.dds",
    "plunder_background.dds", "plunder_background.dds", "plunder_background.dds", "plunder_background.dds",
    "plunder_background.dds", "plunder_background.dds", "plunder_background.dds", "plunder_background.dds",
};
// The backdrops of the time of day are the ship's (PS_SHIP + PlunderBackdropOfDay); the rich ones the treasure
// fleet's.
static const int PLUNDER_BACKDROP_RICH = PS_TREASURE_FLEET;
// By specialist (BeginPlunderScene's specialist in PS_SPECIALIST).
static const char* s_specialistModels[SPECIALIST_KIND_COUNT] = {
    "carpenter.kfm", "sailmaker.kfm", "cooper.kfm", "gunner.kfm",
    "surgeon.kfm", "navigator.kfm", "quartermaster.kfm", "cook.kfm",
};

int g_plunderScene;
int g_plunderAnimation;
SceneModel* g_sceneBackdrop;
int g_leaderSceneIdleOverride;
int g_leaderSceneDialogLine;
#ifdef PIRATES_MODERN
double g_sceneAnimationTimeMs;
#else
int g_sceneAnimationTimeMs;
#endif

static SceneModel* s_plunderModels[PM_COUNT];
static SceneModel* s_plunderAmbient;
static SceneModel* s_plunderCandle;
static NiTexturePtr s_spPlunderBackdropTexture;

static __forceinline int PlunderBackdropOfDay()
{
    if (g_timeOfDay >= PLUNDER_DAY_FROM && g_timeOfDay < PLUNDER_SUNSET_FROM) {
        return PS_SHIP;
    }
    if (g_timeOfDay >= PLUNDER_SUNSET_FROM && g_timeOfDay < PLUNDER_NIGHT_FROM) {
        return PS_SHIP_SUNSET;
    }
    return PS_SHIP_NIGHT;
}

static __forceinline SceneModel* NewPlunderCrewman(int kind, int index)
{
    return CreateCrewmanModel(kind, index, CREWMAN_NO_SEED, NULL, NULL, NULL, -1, g_spActorRoot);
}

static __forceinline SceneModel* NewPlunderModel(const char* path, NiNode* parent)
{
    return new SceneModel(path, PLUNDER_LOAD_FLAGS, parent, 0, 0, 0, 0, MODEL_WHITE, 0, 0, 0, 0);
}

static void DeletePlunderModel(SceneModel*& model)
{
    if (model != NULL) {
        delete model;
        model = NULL;
    }
}

void BeginPlunderScene(int scene, int specialist, bool bUnlit)
{
    WaitCursor waitCursor;
    g_sceneSavedShadow = g_lightDirection;
    g_lightDirection = NiPoint3(PLUNDER_SHADOW_X, PLUNDER_SHADOW_Y, PLUNDER_SHADOW_Z);
    PushScreenState(g_screenId | SCREEN_ID_PLUNDER);
    s_plunderCandle = NULL;
    switch (scene) {
        case PS_SHIP_SUNSET:
        case PS_TREASURE_FLEET_SUNSET:
            g_sceneBackdrop = new SceneModel(g_spSetRoot, "plunder_s_background.nif", 0, 0, 0, 0,
                                             MODEL_WHITE, 0, 0, 0, 0, PLUNDER_LOAD_FLAGS);
            break;
        case PS_SHIP_NIGHT:
        case PS_TREASURE_FLEET_NIGHT:
            g_sceneBackdrop = new SceneModel(g_spSetRoot, "plunder_n_background.nif", 0, 0, 0, 0,
                                             MODEL_WHITE, 0, 0, 0, 0, PLUNDER_LOAD_FLAGS);
            break;
        case PS_RAMPARTS:
        case PS_LAND_BATTLE:
            g_sceneBackdrop = new SceneModel(g_spSetRoot, "pl_ramparts_floor&lights.nif", 0, 0, 0, 0,
                                             MODEL_WHITE, 0, 0, 0, 0, PLUNDER_LOAD_FLAGS);
            break;
        case PS_DIVIDE_PLUNDER_ASK:
        case PS_DIVIDE_PLUNDER:
            g_sceneBackdrop = new SceneModel(g_spSetRoot, "div_plndr.nif", 0, 0, 0, 0, MODEL_WHITE, 0,
                                             0, 0, 0, PLUNDER_LOAD_FLAGS);
            break;
        default:
            g_sceneBackdrop = NewPlunderModel("plunder_background.nif", g_spSetRoot);
            break;
    }
    if (!bUnlit) {
        g_sceneBackdrop->SetLitNode(g_spActorRoot);
    }

    int width = 0;
    int height = 0;
    switch (scene) {
        case PS_SPECIALIST:
        case PS_CREW_JOINS:
            s_spPlunderBackdropTexture =
                LoadInterfaceTexture(s_plunderBackdrops[PlunderBackdropOfDay()], 0, 0, &width, &height);
            break;
        case PS_SPECIALIST_RICH:
            s_spPlunderBackdropTexture = LoadInterfaceTexture(
                s_plunderBackdrops[PLUNDER_BACKDROP_RICH + PlunderBackdropOfDay()], 0, 0, &width, &height);
            scene = PS_SPECIALIST;
            break;
        case PS_CREW_JOINS_RICH:
            s_spPlunderBackdropTexture = LoadInterfaceTexture(
                s_plunderBackdrops[PLUNDER_BACKDROP_RICH + PlunderBackdropOfDay()], 0, 0, &width, &height);
            scene = PS_CREW_JOINS;
            break;
        case PS_SURRENDER:
        case PS_SURRENDER_RICH:
            s_spPlunderBackdropTexture =
                LoadInterfaceTexture(s_plunderBackdrops[PlunderBackdropOfDay()], 0, 0, &width, &height);
            scene = PS_SURRENDER;
            break;
        default:
            s_spPlunderBackdropTexture = LoadInterfaceTexture(s_plunderBackdrops[scene], 0, 0, &width, &height);
            break;
    }

    s_plunderAmbient = NewPlunderModel("plunder_ambient.nif", g_spActorRoot);
    s_plunderAmbient->SetZBuffer(false, false);
    g_plunderScene = scene;
    if (scene <= PS_SHIP_NIGHT || scene == PS_RAMPARTS || scene == PS_LAND_BATTLE) {
        s_plunderModels[PM_FIGURE_A] = NewPlunderCrewman(CREWMAN_PLUNDER_SHIP, 0);
        s_plunderModels[PM_FIGURE_B] = NewPlunderCrewman(CREWMAN_PLUNDER_SHIP, 1);
        s_plunderModels[PM_PROP] = NewPlunderModel("plunder_box.kfm", g_spActorRoot);
        s_plunderModels[PM_CAMERA] = NewPlunderModel("cam_plunder.kfm", g_spSetRoot);
    }
    if (scene >= PS_TREASURE_FLEET && scene <= PS_TREASURE_FLEET_NIGHT) {
        s_plunderModels[PM_FIGURE_A] = NewPlunderCrewman(CREWMAN_PLUNDER_TREASURE, 0);
        s_plunderModels[PM_FIGURE_B] = NewPlunderCrewman(CREWMAN_PLUNDER_TREASURE, 1);
        s_plunderModels[PM_PROP] = new SceneModel(g_spActorRoot, "treas_fleet_plund_chest.kfm", 0, 0, 0, 0,
                                                  MODEL_WHITE, 0, 0, 0, 0, PLUNDER_LOAD_FLAGS);
        s_plunderModels[PM_CAMERA] = new SceneModel(g_spSetRoot, "cam_plunder.kfm", 0, 0, 0, 0,
                                                    MODEL_WHITE, 0, 0, 0, 0, PLUNDER_LOAD_FLAGS);
    }
    if (scene == PS_SPECIALIST || scene == PS_CREW_JOINS) {
        if (scene == PS_SPECIALIST) {
            s_plunderModels[PM_FIGURE_A] = NewPlunderModel(s_specialistModels[specialist], g_spActorRoot);
        } else {
            s_plunderModels[PM_FIGURE_A] = NewPlunderCrewman(CREWMAN_RECRUIT, rand() % PLUNDER_RECRUIT_VARIANTS);
        }
        s_plunderModels[PM_FIGURE_B] = LoadCharacterModel(g_spActorRoot, "rec_spec_pc.kfm", 0, 0, 0, 0,
                                                          MODEL_WHITE, 0, 0, 0, 0, 0);
        s_plunderModels[PM_PROP] = NewPlunderCrewman(CREWMAN_JOINING, 0);
        s_plunderModels[PM_CAMERA] = NewPlunderModel("cam_plunder.kfm", g_spSetRoot);
        s_plunderModels[PM_EXTRA_A] = NewPlunderCrewman(CREWMAN_JOINING, 1);
        s_plunderModels[PM_EXTRA_B] = NewPlunderCrewman(CREWMAN_JOINING, 2);
    } else if (scene == PS_SURRENDER) {
        // The surrendering captain: a pirate's first mate, else a merchant captain of the nation, one of four.
        String captain;
        if (specialist == NAT_Pirate) {
            captain = "firstmate_surrender.kfm";
        } else {
            captain.Format("merch_cap_%1c%1d_surrender.kfm", "sefd"[specialist], rand() % 4 + 1);
        }
        s_plunderModels[PM_FIGURE_A] = NewPlunderModel(captain.m_chars, g_spActorRoot);
        s_plunderModels[PM_FIGURE_B] = LoadCharacterModel(g_spActorRoot, "pc_surrender.kfm", 0, 0, 0, 0,
                                                          MODEL_WHITE, 0, 0, 0, 0, 0);
        s_plunderModels[PM_PROP] = NewPlunderModel("surrender_sword.kfm", g_spActorRoot);
        s_plunderModels[PM_CAMERA] = NewPlunderModel("cam_plunder.kfm", g_spSetRoot);
        s_plunderModels[PM_EXTRA_A] = NewPlunderCrewman(CREWMAN_JOINING, 1);
        s_plunderModels[PM_EXTRA_B] = NewPlunderCrewman(CREWMAN_JOINING, 2);
        g_plunderAnimation = PLUNDER_ANIM_SURRENDER;
    } else if (scene == PS_DIVIDE_PLUNDER_ASK || scene == PS_DIVIDE_PLUNDER) {
        s_plunderModels[PM_CAMERA] = NewPlunderModel("div_plndr_camera.kfm", g_spSetRoot);
        s_plunderModels[PM_FIGURE_B] = LoadCharacterModel(g_spActorRoot, "div_plndr_pc.kfm", 0, 0, 0, 0,
                                                          MODEL_WHITE, 0, 0, 0, 0, 0);
        s_plunderModels[PM_FIGURE_A] = NewPlunderCrewman(CREWMAN_DIVIDE_PLUNDER, 0);
        s_plunderModels[PM_EXTRA_A] = NewPlunderCrewman(CREWMAN_DIVIDE_PLUNDER, 1);
        s_plunderModels[PM_EXTRA_B] = NewPlunderCrewman(CREWMAN_DIVIDE_PLUNDER, 2);
        s_plunderModels[PM_EXTRA_C] = NewPlunderCrewman(CREWMAN_DIVIDE_PLUNDER, 3);
        s_plunderModels[PM_PROP] = NewPlunderModel("div_plndr_gold.kfm", g_spActorRoot);
        SceneModel* candle = NewPlunderModel("fx_candle_flame.kfm", g_spActorRoot);
        candle->m_duration = -1.0f;
        s_plunderCandle = candle;
        // The player in his rank with the nation of the city last visited; as he started in a pirate or native one.
        if (g_lastCityVisited == -1 || g_cityStats[g_lastCityVisited].nation >= NAT_Pirate) {
            DressPlayerModel(s_plunderModels[PM_FIGURE_B], R_None, (eNation)g_player.allegiance, g_player.aging);
        } else {
            char nation = g_cityStats[g_lastCityVisited].nation;
            int promotion = (unsigned char)g_player.promotions[nation];
            eRank rank;
            if (promotion < R_None) {
                rank = R_None;
            } else if (promotion > R_Duke) {
                rank = R_Duke;
            } else {
                rank = (eRank)promotion;
            }
            DressPlayerModel(s_plunderModels[PM_FIGURE_B], rank, (eNation)nation, g_player.aging);
        }
        g_plunderAnimation = scene == PS_DIVIDE_PLUNDER_ASK ? PLUNDER_ANIM_DIVIDE_ASK : PLUNDER_ANIM_DIVIDE;
        AttachEffectToDummies(g_sceneBackdrop, "fx_candle", s_plunderCandle, 100, -1);
        SetDummyEffectsState(g_sceneBackdrop, "fx_candle", s_plunderCandle, 1);
        DeletePlunderModel(s_plunderAmbient);
    }

    PushSceneCamera(s_plunderModels[PM_CAMERA], "Camera All");
    SetCameraNearFar(g_spCamera, PLUNDER_NEAR_PLANE, PLUNDER_FAR_PLANE);
    g_leaderSceneIdleOverride = 0;
    g_leaderSceneDialogLine = -1;
    NiPoint3 shadowPoint;
    shadowPoint = GetNodePosition(g_sceneBackdrop, "shadow_01");
    g_sceneBackdrop->m_shadowPoint = shadowPoint;
    if (s_plunderAmbient != NULL) {
        s_plunderAmbient->m_shadowPoint = shadowPoint;
    }
    for (int i = 0; i < PM_COUNT; i++) {
        if (s_plunderModels[i] != NULL) {
            s_plunderModels[i]->m_shadowPoint = shadowPoint;
        }
    }
    PushWorldLightsOff();
    g_pWater->Hide();
    g_sceneTimeMs = g_currentScaledInputLogTimeMs;
#if defined(PIRATES_MODERN)
    // The divide tune starts with the offer screen; the accepted division keeps it rather than restarting it.
    if (g_goldMusic != 0 && scene == PS_DIVIDE_PLUNDER_ASK) {
        PrepareMusic(S2D_Carib_DivPlunder, -1, -1, -1);
        StartPreparedMusic();
    } else if (scene == PS_DIVIDE_PLUNDER && !(g_goldMusic != 0 && g_bMusicPlaying)) {
#else
    if (scene == PS_DIVIDE_PLUNDER) {
#endif
        PrepareMusic(S2D_Carib_DivPlunder, -1, -1, -1);
        StartPreparedMusic();
    }
    FlushInput();
}

void DrawPlunderScene()
{
    g_sceneAnimationTimeMs++;
    int animation;
    if (g_plunderScene == PS_SPECIALIST || g_plunderScene == PS_CREW_JOINS) {
        animation = PLUNDER_ANIM_JOIN;
    } else {
        animation = PLUNDER_ANIM_LOOT;
        if (g_plunderScene == PS_SURRENDER) {
            animation = g_plunderAnimation;
#ifdef PIRATES_MODERN
            if (g_currentScaledInputLogTimeMs - g_sceneTimeMs
                > s_plunderModels[PM_FIGURE_B]->GetAnimationKeyTimeMs(g_plunderAnimation, NULL)) {
#else
            if ((unsigned int)(g_currentScaledInputLogTimeMs - g_sceneTimeMs)
                > (unsigned int)s_plunderModels[PM_FIGURE_B]->GetAnimationKeyTimeMs(g_plunderAnimation, NULL)) {
#endif
                g_plunderAnimation = PLUNDER_ANIM_SURRENDER_IDLE;
                animation = PLUNDER_ANIM_SURRENDER_IDLE;
            }
        }
        if (g_plunderScene == PS_DIVIDE_PLUNDER_ASK) {
            animation = g_plunderAnimation;
        } else if (g_plunderScene == PS_DIVIDE_PLUNDER) {
            animation = g_plunderAnimation;
            if (g_plunderAnimation == PLUNDER_ANIM_DIVIDE
#ifdef PIRATES_MODERN
                && g_currentScaledInputLogTimeMs - g_sceneTimeMs
                       > s_plunderModels[PM_EXTRA_A]->GetAnimationKeyTimeMs(PLUNDER_ANIM_DIVIDE, NULL)) {
#else
                && (unsigned int)(g_currentScaledInputLogTimeMs - g_sceneTimeMs)
                       > (unsigned int)s_plunderModels[PM_EXTRA_A]->GetAnimationKeyTimeMs(PLUNDER_ANIM_DIVIDE, NULL)) {
#endif
                animation = PLUNDER_ANIM_DIVIDE_IDLE;
                g_plunderAnimation = PLUNDER_ANIM_DIVIDE_IDLE;
                g_sceneTimeMs = g_currentScaledInputLogTimeMs;
            }
        }
    }
    if (g_plunderScene != PS_DIVIDE_PLUNDER_ASK && g_plunderScene != PS_DIVIDE_PLUNDER) {
        QueuePlayMusicIfIdle(S2D_Generic_Plunder, false, 1.0f, false, -1, -1, -1, NULL, -1);
        DrawHudQuad(s_spPlunderBackdropTexture, 0, 0, DESIGN_WIDTH, DESIGN_HEIGHT, 0, 0, g_hudWidth,
                 g_hudHeight, PLUNDER_BACKDROP_COLOUR, HQF_BACKDROP);
#ifdef PIRATES_MODERN
        // Widescreen: the 4:3 backdrop centred with black bars; vanilla's fills a 4:3 screen.
        PillarboxFrame();
#endif
    }

    g_screenId |= SCREEN_DRAW_BACKDROP;
    g_sceneBackdrop->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, -1, 0);
    s_plunderModels[PM_FIGURE_A]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                       g_currentScaledInputLogTimeMs - g_sceneTimeMs);
    s_plunderModels[PM_FIGURE_B]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                       g_currentScaledInputLogTimeMs - g_sceneTimeMs);
    s_plunderModels[PM_PROP]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                   g_currentScaledInputLogTimeMs - g_sceneTimeMs);
    if (g_plunderScene == PS_SPECIALIST || g_plunderScene == PS_CREW_JOINS) {
        s_plunderModels[PM_EXTRA_A]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                          g_currentScaledInputLogTimeMs - g_sceneTimeMs);
        s_plunderModels[PM_EXTRA_B]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                          g_currentScaledInputLogTimeMs - g_sceneTimeMs);
    }
    if (g_plunderScene == PS_DIVIDE_PLUNDER_ASK || g_plunderScene == PS_DIVIDE_PLUNDER) {
        s_plunderModels[PM_EXTRA_A]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                          g_currentScaledInputLogTimeMs - g_sceneTimeMs);
        s_plunderModels[PM_EXTRA_B]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                          g_currentScaledInputLogTimeMs - g_sceneTimeMs);
        s_plunderModels[PM_EXTRA_C]->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, animation,
                                          g_currentScaledInputLogTimeMs - g_sceneTimeMs);
    }
    if (s_plunderAmbient != NULL) {
        s_plunderAmbient->Draw(0, 0, 0, MakeEulerRotation(0.0f, 0.0f, 0.0f), 100, -1,
                               g_currentScaledInputLogTimeMs - g_sceneTimeMs);
    }
    PoseSceneCamera(s_plunderModels[PM_CAMERA], animation, 0);
    SetCameraNearFar(g_spCamera, PLUNDER_DRAWN_NEAR_PLANE, PLUNDER_DRAWN_FAR_PLANE);
}

void EndPlunderScene()
{
    PopScreenState();
    PopCamera();
    if (s_plunderCandle != NULL) {
        RemoveEffectFromDummies(g_sceneBackdrop, "fx_candle", s_plunderCandle);
    }
    s_spPlunderBackdropTexture = NULL;
    DeletePlunderModel(g_sceneBackdrop);
    for (int i = 0; i < PM_COUNT; i++) {
        DeletePlunderModel(s_plunderModels[i]);
    }
    DeletePlunderModel(s_plunderAmbient);
    DeletePlunderModel(s_plunderCandle);
    g_lightDirection = g_sceneSavedShadow;
    PopWorldLights();
    g_bUpdateEffects = 1;
    g_pWater->Show();
    if (g_plunderScene == PS_DIVIDE_PLUNDER && g_bMusicPlaying) {
        ReleaseSound2D(&g_musicSound);
        g_bMusicPlaying = 0;
    }
}
