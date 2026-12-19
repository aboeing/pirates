// The mouse wheel and the X buttons.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif
#include "input/Input.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <NiCamera.h>
#include <NiStream.h>
#include <NiTStringMap.h>

#include "audio/AudioScripts.h"
#include "audio/AudioSystem.h"
#include "audio/GameAudio.h"
#include "audio/GoldMusic.h"
#include "core/AssetIndex.h"
#include "core/FileStream.h"
#include "core/IniFile.h"
#include "core/MathUtil.h"
#include "core/Remarks.h"
#include "core/String.h"
#include "core/TextFormat.h"
#include "game/GameGlobals.h"
#include "pedia/Pedia.h"
#include "pedia/PediaNavigation.h"
#include "platform/MovieAndGamepad.h"
#include "platform/WinMain.h"
#ifdef PIRATES_MODERN
#include "cheats/Console.h"
#include "platform/Application.h"
#include "platform/CrashHandler.h"
#include "platform/Gamepad.h"
#include "ui/ControlsPage.h"
#endif
#include "quest/TreasureMaps.h"
#include "render/AdvancedLighting.h"
#include "render/HudDraw.h"
#include "render/Renderer.h"
#include "render/ScreenShot.h"
#include "render/Widescreen.h"
#include "sailing/SailingLoop.h"
#include "sailing/SailingRender.h"
#include "ui/FxWidgets.h"
#include "ui/MessageBox.h"
#ifdef PIRATES_MODERN
#include "ui/NamePicker.h"
#include "ui/PadGlyphs.h"
#endif
#include "menu/PauseMenu.h"
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
#include "platform/SdlHost.h"
#endif

short g_clickRegionY1[CLICK_REGION_MAX];
short g_clickRegionX1[CLICK_REGION_MAX];
short g_clickRegionY0[CLICK_REGION_MAX];
short g_clickRegionX0[CLICK_REGION_MAX];
short g_clickRegionIds[CLICK_REGION_MAX];
short g_clickRegionCount;

// The middle of the interface until the mouse first moves: set when the program starts, as the original's static
// initialisers do.
int g_cursorX = g_interfaceWidth / 2;
int g_cursorY = g_interfaceHeight / 2;
int g_clickX;
int g_clickY;
int g_clickButton;
int g_mouseButtons;
int g_clickShift;
int g_clickCtrl;

int g_freeCameraAngles[3];
NiPoint3 g_freeCameraPosition;

// The mouse as the message filter last saw it; GetRawInput latches it into the g_click* globals.
static int s_mouseDownX;
static int s_mouseDownY;
static int s_mouseClick;
static int s_mouseButtons;
static int s_mouseShift;
static int s_mouseCtrl;

// Never set: when it is, every input message reads as Esc.
static bool s_bForceEscape;

// Per gamepad, the input log timer tick of its last read.
static int s_gamepadReadTick[GAMEPAD_LAST_PORT + 1];

#ifdef PIRATES_MODERN
// The presses of the pad's last poll that GetGamepadKey has made keys of. The original polled again on every read
// after the first in a tick, which moved g_gamepadPrevTimeMs past the poll's other presses: of two buttons pressed
// together (or within a poll), one was lost. Now a read gives out the poll's next press, and polls again only when
// none is left.
static const GamepadChannel* s_gamepadTaken[GAMEPAD_CHANNEL_COUNT];
static int s_gamepadTakenCount;
// The map is reading (the taken presses are skipped), and the press it read last.
static bool s_bGamepadTaking;
static const GamepadChannel* s_pGamepadLastPress;
// The poll's presses are spent: a key came without a press under it (a timed or held one), so another read of the
// same poll could give it again.
static bool s_bGamepadPollSpent;
// FlushInput is running. It throws away the keys and clicks that are waiting, but not the pads' presses: a poll's are
// given out once each (above) and gone at the next poll, so there is nothing of the pads' waiting. The original's
// flush polled the pads again, which threw away the presses made since the frame's poll that no read had been
// offered: a press made while a box was opening, and at a low frame rate one a good while before it showed.
static bool s_bInputFlushing;

void SetInputFlushing(bool flushing) {
    s_bInputFlushing = flushing;
}

bool IsGamepadPressTaken(const GamepadChannel& channel) {
    if (!s_bGamepadTaking) {
        return false;
    }
    for (int i = 0; i < s_gamepadTakenCount; i++) {
        if (s_gamepadTaken[i] == &channel) {
            return true;
        }
    }
    return false;
}

void NoteGamepadPress(const GamepadChannel& channel) {
    if (s_bGamepadTaking) {
        s_pGamepadLastPress = &channel;
    }
}
#endif

// The last KEY_HISTORY_LENGTH gamepad keys, shown by the Menu remarks at detail level.
const int KEY_HISTORY_LENGTH = 20;
static unsigned char s_keyHistory[KEY_HISTORY_LENGTH];
static int s_keyHistoryEnd;

static int s_freeCameraLastX;
static int s_freeCameraLastY;

// KeyMap.ini's "numN" names, by N: the keys of the numeric keypad with Num Lock off.
static int s_numpadKeys[10] = {
    0,
    INPUT_KEY_VIRTUAL + VK_END,
    INPUT_KEY_VIRTUAL + VK_DOWN,
    INPUT_KEY_VIRTUAL + VK_NEXT,
    INPUT_KEY_VIRTUAL + VK_LEFT,
    INPUT_KEY_VIRTUAL + VK_CLEAR,
    INPUT_KEY_VIRTUAL + VK_RIGHT,
    INPUT_KEY_VIRTUAL + VK_HOME,
    INPUT_KEY_VIRTUAL + VK_UP,
    INPUT_KEY_VIRTUAL + VK_PRIOR,
};

// The on-screen keypad's click regions (a 3 x 3 grid, row by row) that GetInputAxis reads as arrows.
enum {
    KEYPAD_REGION_UP = 0xc9,
    KEYPAD_REGION_LEFT = 0xcb,
    KEYPAD_REGION_RIGHT = 0xcd,
    KEYPAD_REGION_DOWN = 0xcf,
};

// The debug keys (with g_bEnableDebugKeys): control characters, Ctrl + the letter.
enum {
    DEBUG_KEY_RELOAD_LIGHTING = 'A' - '@',
    DEBUG_KEY_LIST_TEXTURES = 'C' - '@',
    DEBUG_KEY_TEXTURE_STATS = 'D' - '@',
    DEBUG_KEY_MEMORY_STATS = 'E' - '@',
    DEBUG_KEY_FPS = 'F' - '@',
    DEBUG_KEY_LOAD_PEDIA_TITLES = 'O' - '@',
    DEBUG_KEY_VOICE_STATS = 'S' - '@',
    DEBUG_KEY_BUILD_VERSION = 'V' - '@',
#ifdef PIRATES_MODERN
    // One line in audio/GoldMusic.h's music-trace.log: what is playing, from which file, how far in.
    DEBUG_KEY_MUSIC_TRACE = 'M' - '@',
#endif
};

const int DEBUG_TEXT_SIZE = 100;
const float FREE_CAMERA_STEP = 10.0f;
// WaitForKey's poll.
const DWORD WAIT_FOR_KEY_POLL_MS = 10;
// WM_MOUSEWHEEL's delta is the high word, signed: above this the wheel turned towards the user.
const WORD WHEEL_DELTA_SIGN = 0x8000;
// The key maps' hash tables.
const unsigned int KEY_MAP_HASH_SIZE = 61;

#ifdef PIRATES_MODERN
int g_controlScheme = CTRL_SCHEME_Numpad;
// The WASD scheme's key map: the user's copy in the user's game directory, else the release's beside the exe.
static const char* const s_wasdKeyMapFile = "KeyMap_WASD.ini";
// The last WM_KEYDOWN, for DismissKeys: its message time and whether it was an auto-repeat (the WM_CHAR that follows
// it belongs to it); and whether GetRawInput's last input came from a gamepad.
static unsigned int s_keyDownTimeMs;
static bool s_bKeyDownRepeat;
static bool s_bLastInputGamepad;
#endif

bool OutputMenuRemarksF(int level, const char* format, ...) {
    if (!g_bOutputRemarks || (level != RL_Always && g_remarkLevels == 0)) {
        return false;
    }
    va_list args;
    va_start(args, format);
    return OutputRemarksVF(g_menuRemarkGroup, level, format, args);
}

bool FilterInputMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    int button = 0;
    if (!g_app.m_bActive || g_app.m_bLoggedOff) {
        return false;
    }
#ifdef PIRATES_MODERN
    if (ConsoleFilterMessage(msg, wParam, lParam)) {
        return true;
    }
    // Widescreen: the interface is a 4:3 rectangle centred in the screen, so the client point is moved to where the
    // interface code below (the cursor, the click latch, the widgets' hit test, all "x * width / window width")
    // expects it. Vanilla stretches the interface over the window. The cursor and the click take the HUD point
    // directly (truncated once, as vanilla's) and unclamped: beside the HUD (outside 0..640) the mouse is over the
    // world there. The wheel and XBUTTONDOWN carry screen coordinates: FInterface::OnMouse maps those after
    // ScreenToClient.
    bool mouseMapped = false;
    int mouseX = 0;  // the HUD point
    int mouseY = 0;
    // The keyboard and mouse as the device in use (platform/Gamepad.h): a key, a button, the wheel, or a real move.
    if (IsTextEntryActive() && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)) {
        // A name being typed (ui/NamePicker.h): an on-screen keyboard's keys come while the player holds the pad.
    } else if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_MOUSEWHEEL
        || (msg >= WM_LBUTTONDOWN && msg <= WM_XBUTTONDBLCLK)) {
        NoteKeyboardMouseInput();
    } else if (msg == WM_MOUSEMOVE) {
        NoteMouseMoveInput((short)LOWORD(lParam), (short)HIWORD(lParam));
    }
    if (msg >= WM_MOUSEFIRST && msg <= WM_XBUTTONDBLCLK && msg != WM_MOUSEWHEEL && msg != WM_XBUTTONDOWN) {
        MapMouseToHud((short)LOWORD(lParam), (short)HIWORD(lParam), &mouseX, &mouseY);
        lParam = MapMouseLParam(lParam);
        mouseMapped = true;
    }
#endif
    if (g_pInterface != NULL && msg >= WM_MOUSEFIRST && msg <= WM_XBUTTONDBLCLK) {
        g_pInterface->OnMouse(msg, wParam, lParam);
    }
    switch (msg) {
    case WM_KEYDOWN:
        g_lastVKeyPressed = wParam;
#ifdef PIRATES_MODERN
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        s_keyDownTimeMs = (unsigned int)SdlMessageTime();
#else
        s_keyDownTimeMs = (unsigned int)GetMessageTime();
#endif
        s_bKeyDownRepeat = (lParam & (1 << 30)) != 0;
#endif
        break;
    case WM_KEYUP:
        if (wParam == VK_SNAPSHOT) {
            g_bPrintScreenPressed = 1;
        }
        break;
    case WM_CHAR:
        g_lastCharTyped = wParam;
        break;
    case WM_SYSKEYDOWN:
        if (wParam != VK_F10) {
            return false;
        }
        g_lastVKeyPressed = wParam;
        break;
    case WM_SYSKEYUP:
        if (wParam == VK_SNAPSHOT) {
            g_bPrintScreenPressed = 1;
            g_pScreenShot->m_bRedrawWithoutInterface = true;
        }
        break;
    case WM_MOUSEMOVE:
#ifdef PIRATES_MODERN
        // A resting mouse's messages do not take the spyglass from the pad's stick; a real move does.
        if (IsPadSpyglassUp()) {
            break;
        }
        g_cursorX = mouseX;
        g_cursorY = mouseY;
#else
        g_cursorX = LOWORD(lParam) * g_interfaceWidth / g_windowWidth;
        g_cursorY = HIWORD(lParam) * g_interfaceHeight / g_windowHeight;
#endif
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        button = MOUSE_BUTTON_LEFT;
        g_mouseDown |= MOUSE_BUTTON_LEFT;
        break;
    case WM_LBUTTONUP:
        g_mouseDown &= ~MOUSE_BUTTON_LEFT;
        break;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        button = MOUSE_BUTTON_RIGHT;
        g_mouseDown |= MOUSE_BUTTON_RIGHT;
        break;
    case WM_RBUTTONUP:
        g_mouseDown &= ~MOUSE_BUTTON_RIGHT;
        break;
    case WM_MBUTTONDOWN:
        button = MOUSE_BUTTON_MIDDLE;
        break;
    case WM_MOUSEWHEEL:
        if (g_pedia.m_bOpen) {
            if (HIWORD(wParam) > WHEEL_DELTA_SIGN) {
                g_pedia.ScrollDown(1);
            } else if (HIWORD(wParam) < WHEEL_DELTA_SIGN) {
                g_pedia.ScrollUp(1);
            }
        } else if (HIWORD(wParam) > WHEEL_DELTA_SIGN) {
            if (++g_zoomLevel > ZOOM_LEVEL_MAX) {
                g_zoomLevel = ZOOM_LEVEL_MAX;
            }
        } else if (HIWORD(wParam) < WHEEL_DELTA_SIGN) {
            if (--g_zoomLevel < ZOOM_LEVEL_MIN) {
                g_zoomLevel = ZOOM_LEVEL_MIN;
            }
        }
        break;
    case WM_XBUTTONDOWN:
        if (g_pedia.m_bOpen) {
            if (LOWORD(wParam) == MK_XBUTTON1) {
                g_pedia.HistoryBack();
            } else if (LOWORD(wParam) == MK_XBUTTON2) {
                g_pedia.HistoryForward();
            }
        }
        break;
    default:
        return false;
    }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if ((SdlKeyToggle(VK_NUMLOCK) & 1) != 0 && SdlKeyState(VK_NUMLOCK) == 0) {
#else
    if ((GetKeyState(VK_NUMLOCK) & 1) != 0 && GetAsyncKeyState(VK_NUMLOCK) == 0) {
#endif
        SetNumLock(false);
    }
    if (button != 0 || g_mouseDown != s_mouseButtons) {
        s_mouseButtons = g_mouseDown;
#ifdef PIRATES_MODERN
        if (mouseMapped) {
            s_mouseDownX = mouseX;
            s_mouseDownY = mouseY;
        } else {
            s_mouseDownX = LOWORD(lParam) * g_interfaceWidth / g_windowWidth;
            s_mouseDownY = HIWORD(lParam) * g_interfaceHeight / g_windowHeight;
        }
#else
        s_mouseDownX = LOWORD(lParam) * g_interfaceWidth / g_windowWidth;
        s_mouseDownY = HIWORD(lParam) * g_interfaceHeight / g_windowHeight;
#endif
        g_lastVKeyPressed = button;
        s_mouseClick = button;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        s_mouseCtrl = HIBYTE(SdlKeyState(VK_CONTROL));
        s_mouseShift = HIBYTE(SdlKeyState(VK_SHIFT));
#else
        s_mouseCtrl = HIBYTE(GetAsyncKeyState(VK_CONTROL));
        s_mouseShift = HIBYTE(GetAsyncKeyState(VK_SHIFT));
#endif
    }
    if (s_bForceEscape) {
        g_lastCharTyped = '\x1b';
        g_lastVKeyPressed = 0;
        return true;
    }
    if (g_lastCharTyped != 0) {
        g_lastVKeyPressed = 0;
    }
    return true;
}

int WaitForKey(unsigned int timeoutMs) {
    int key = 0;
#ifdef PIRATES_MODERN
    double start = GetElapsedTimeMs();
#else
    unsigned int start = GetElapsedTimeMs();
#endif
    if (!g_bQuitting) {
        while ((key = GetRawInput(NULL)) == 0 && GetElapsedTimeMs() - start < timeoutMs) {
#ifdef PIRATES_MODERN
            // A still picture waiting for the player, as long as he likes: not a hang.
            NoteFrameForHangWatchdog(g_app.m_hWnd);
#endif
            Sleep(WAIT_FOR_KEY_POLL_MS);
            if (g_bQuitting) {
                break;
            }
        }
    }
    FlushInput();
    return key;
}

void AddClickRegionSized(int id, int x, int y, int width, int height) {
    AddClickRegion(id, x, y, x + width, y + height);
}

bool HasClickRegion(int id) {
    for (int i = 0; i < g_clickRegionCount; i++) {
        if (g_clickRegionIds[i] == id) {
            return true;
        }
    }
    return false;
}

void RemoveClickRegion(int id) {
    for (int i = 0; i < g_clickRegionCount; i++) {
        if (g_clickRegionIds[i] == id) {
            if (i < g_clickRegionCount - 1) {
                memmove(&g_clickRegionIds[i], &g_clickRegionIds[i + 1], (g_clickRegionCount - i - 1) * sizeof(short));
                memmove(&g_clickRegionX0[i], &g_clickRegionX0[i + 1], (g_clickRegionCount - i - 1) * sizeof(short));
                memmove(&g_clickRegionY0[i], &g_clickRegionY0[i + 1], (g_clickRegionCount - i - 1) * sizeof(short));
                memmove(&g_clickRegionX1[i], &g_clickRegionX1[i + 1], (g_clickRegionCount - i - 1) * sizeof(short));
                memmove(&g_clickRegionY1[i], &g_clickRegionY1[i + 1], (g_clickRegionCount - i - 1) * sizeof(short));
            }
            g_clickRegionCount--;
            return;
        }
    }
}

int HitTestClickRegions(int x, int y) {
    for (int i = 0; i < g_clickRegionCount; i++) {
        if (x >= g_clickRegionX0[i] && x < g_clickRegionX1[i] && y >= g_clickRegionY0[i] && y < g_clickRegionY1[i]) {
            return g_clickRegionIds[i];
        }
    }
    return -1;
}

// ---- The gamepad's key maps

static bool IsInputType(const char* inputType, const char* name) {
    if (inputType != NULL && name != NULL && _stricmp(inputType, name) == 0) {
        return true;
    }
    return false;
}

static int FirstPressedChannel(const GamepadInput& pad) {
    for (int i = 0; i < GAMEPAD_CHANNEL_COUNT; i++) {
        if (WasPressed(pad.channels[i])) {
            return INPUT_KEY_GAMEPAD + i;
        }
    }
    return 0;
}

// One trigger held and the other pressed.
static bool TriggerChordPressed(const GamepadInput& pad) {
    return (pad.channels[GPAD_LEFT_TRIGGER].value != 0.0f && WasPressed(pad.channels[GPAD_RIGHT_TRIGGER]))
        || (pad.channels[GPAD_RIGHT_TRIGGER].value != 0.0f && WasPressed(pad.channels[GPAD_LEFT_TRIGGER]));
}

bool GamepadButtonFired(int pad, int channel) {
    if (pad == 0) {
        pad = g_activeGamepadPort;
    }
    GamepadChannel& state = g_gamepads.pads[pad].channels[channel];
    if (WasPressed(state)) {
        return true;
    }
    if (state.value == 0.0f || (unsigned int)state.nextRepeatMs >= g_gamepadTimeMs) {
        return false;
    }
    state.nextRepeatMs += g_gamepadRepeatIntervalMs;
    return state.nextRepeatMs != 0;
}

#ifdef PIRATES_MODERN
// ---- The menus' navigation (docs/features/gamepad.md D35)
//
// One reading of the pad for every menu: the d-pad and the left stick are the same arrows with the same repeat. The
// original's maps fired a stick on its dead zone's edge but asked for half its travel to name a direction, so a slow
// push was swallowed, and a stick resting on the edge pressed again on every wobble. Here a stick engages past
// s_navStickEngage on its stronger axis and holds until it is back under s_navStickRelease (the values are of the
// travel past the dead zone); it turns to the other axis only when that one has clearly taken over.
static const float s_navStickEngage = 0.3f;
static const float s_navStickRelease = 0.1f;
static const unsigned int s_navRepeatDelayMs = 400;
static const unsigned int s_navRepeatMs = 120;

enum eNavDirection {
    NAV_None = 0,
    NAV_Up = 1,
    NAV_Down = 2,
    NAV_Left = 3,
    NAV_Right = 4,
};

// A direction being held and when it fires next.
struct NavRepeat {
    int direction;
    unsigned int nextMs;
};

static int s_navDpadHeld;
static int s_navLeftStickHeld;
static int s_navRightStickHeld;
static NavRepeat s_navRepeat;
static NavRepeat s_navRightRepeat;

static int GetStickDirection(float x, float y, int held) {
    float absX = (float)fabs((double)x);
    float absY = (float)fabs((double)y);
    if (held != NAV_None) {
        bool vertical = held == NAV_Up || held == NAV_Down;
        float along = vertical ? y : x;
        float across = vertical ? absX : absY;
        int same = vertical ? (along > 0.0f ? NAV_Up : NAV_Down) : (along > 0.0f ? NAV_Right : NAV_Left);
        float absAlong = (float)fabs((double)along);
        if (same == held && absAlong >= s_navStickRelease && !(across >= s_navStickEngage && across > absAlong * 2.0f)) {
            return held;
        }
    }
    if (absX < s_navStickEngage && absY < s_navStickEngage) {
        return NAV_None;
    }
    if (absY >= absX) {
        return y > 0.0f ? NAV_Up : NAV_Down;
    }
    return x > 0.0f ? NAV_Right : NAV_Left;
}

static int GetDpadDirection(const GamepadInput& pad, int held) {
    static const int s_dpadChannels[5] = {-1, GPAD_DPAD_UP, GPAD_DPAD_DOWN, GPAD_DPAD_LEFT, GPAD_DPAD_RIGHT};
    if (held != NAV_None && pad.channels[s_dpadChannels[held]].value != 0.0f) {
        return held;
    }
    for (int direction = NAV_Up; direction <= NAV_Right; direction++) {
        if (pad.channels[s_dpadChannels[direction]].value != 0.0f) {
            return direction;
        }
    }
    return NAV_None;
}

// The direction when it fires: as it comes, then after the delay, then at the repeat rate. Timed by the clock, not
// g_gamepadTimeMs: that one gains a millisecond on every read within a tick (UpdateGamepads keeps it rising), and
// the menus read in tight loops, so it ran about five times as fast as the clock and the original's repeats with it.
static int FireNavRepeat(NavRepeat& repeat, int direction) {
    unsigned int now = (unsigned int)GetElapsedTimeMs();  // whole ms: delays of hundreds, wrap-safe compares
    if (direction == NAV_None) {
        repeat.direction = NAV_None;
        return NAV_None;
    }
    if (direction != repeat.direction) {
        repeat.direction = direction;
        repeat.nextMs = now + s_navRepeatDelayMs;
        return direction;
    }
    if ((int)(now - repeat.nextMs) < 0) {
        return NAV_None;
    }
    repeat.nextMs += s_navRepeatMs;
    if ((int)(now - repeat.nextMs) >= 0) {
        repeat.nextMs = now + s_navRepeatMs;
    }
    return direction;
}

static int GetNavArrowKey(int direction) {
    switch (direction) {
    case NAV_Up:
        return INPUT_KEY_VIRTUAL + VK_UP;
    case NAV_Down:
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    case NAV_Left:
        return INPUT_KEY_VIRTUAL + VK_LEFT;
    case NAV_Right:
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    return 0;
}

// The arrow the d-pad or the left stick fires this read (0: none); the d-pad wins while it is held.
static int ReadNavArrow(const GamepadInput& pad) {
    s_navDpadHeld = GetDpadDirection(pad, s_navDpadHeld);
    s_navLeftStickHeld =
        GetStickDirection(pad.channels[GPAD_LEFT_X].value, pad.channels[GPAD_LEFT_Y].value, s_navLeftStickHeld);
    int direction = s_navDpadHeld != NAV_None ? s_navDpadHeld : s_navLeftStickHeld;
    int fired = FireNavRepeat(s_navRepeat, direction);
    if (fired != NAV_None && g_bHeadlessTest) {
        // For the scripted runs to count the steps.
        char text[64];
        sprintf(text, "headless: pad nav %d at %u\n", fired, (unsigned int)GetElapsedTimeMs());
        OutputDebugStringA(text);
    }
    return GetNavArrowKey(fired);
}

// The right stick up or down, with the same repeat: the original's Home (up) and Page Up (down), the Pedia's next and
// previous entry and the map's zoom.
static int ReadNavRightStick(const GamepadInput& pad) {
    s_navRightStickHeld = GetStickDirection(0.0f, pad.channels[GPAD_RIGHT_Y].value, s_navRightStickHeld);
    switch (FireNavRepeat(s_navRightRepeat, s_navRightStickHeld)) {
    case NAV_Up:
        return INPUT_KEY_VIRTUAL + VK_HOME;
    case NAV_Down:
        return INPUT_KEY_VIRTUAL + VK_PRIOR;
    }
    return 0;
}

// The buttons the menus take as they are (INPUT_KEY_GAMEPAD + the channel), on the press: the sticks' and the
// d-pad's channels are not among them (they are the arrows).
static int ReadMenuButton(const GamepadInput& pad) {
    static const int s_menuButtons[] = {GPAD_START, GPAD_BACK, GPAD_X, GPAD_Y, GPAD_WHITE, GPAD_BLACK,
                                        GPAD_LEFT_TRIGGER, GPAD_RIGHT_TRIGGER, GPAD_LEFT_THUMB, GPAD_RIGHT_THUMB};
    for (int i = 0; i < (int)(sizeof(s_menuButtons) / sizeof(s_menuButtons[0])); i++) {
        if (WasPressed(pad.channels[s_menuButtons[i]])) {
            return INPUT_KEY_GAMEPAD + s_menuButtons[i];
        }
    }
    return 0;
}

// The "Menu" map (D35): A Enter, B Escape, the arrows from the d-pad and the left stick, the right stick the
// original's Home / Page Up, every other button itself: LB / RB the pause menu's tabs (PauseMenu::HandleKey), LT /
// RT the trade screen's whole row, Start the way out of the pause menu, X and Y the screens' own actions.
static int s_padTownMenuDepth;

PadTownMenuScope::PadTownMenuScope() {
    s_padTownMenuDepth++;
}

PadTownMenuScope::~PadTownMenuScope() {
    s_padTownMenuDepth--;
}

// Start on a town screen (PadTownMenuScope): the pause menu, run here, inside the screen's read, as the disconnect
// pause is. Opening it replaces the screen's interface (its click regions and widgets) and closing it deletes the
// menu's own, so the screen's is put back afterwards. No Files page: the town's screens cannot be loaded over.
static bool RunTownPauseMenuFromPad(const GamepadInput& pad) {
    if (s_padTownMenuDepth == 0 || g_pPauseMenu == NULL || g_pPauseMenu->m_open ||
        !WasPressed(pad.channels[GPAD_START])) {
        return false;
    }
    FInterface* screenInterface = g_pInterface;
    g_pPauseMenu->Run(PMP_Options, false, true, false);
    g_pInterface = screenInterface;
    return true;
}

static int GetModernMenuGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (RunTownPauseMenuFromPad(pad)) {
        return 0;
    }
    int arrow = ReadNavArrow(pad);
    int rightStick = ReadNavRightStick(pad);
    if (WasPressed(pad.channels[GPAD_A])) {
        return '\r';
    }
    if (WasPressed(pad.channels[GPAD_B])) {
        return '\x1b';
    }
    if (arrow != 0) {
        return arrow;
    }
    int button = ReadMenuButton(pad);
    if (button != 0) {
        return button;
    }
    return rightStick;
}

// The "Map" map (sailing's map, not the pause menu's page): A and B close it, the arrows as the menus', the right
// stick zooms; Start opens the pause menu (it is the sailing loop's Escape).
static int GetModernMapGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    int arrow = ReadNavArrow(pad);
    int rightStick = ReadNavRightStick(pad);
    if (WasPressed(pad.channels[GPAD_A]) || WasPressed(pad.channels[GPAD_B]) || WasPressed(pad.channels[GPAD_BACK])) {
        return '\x1b';
    }
    if (arrow != 0) {
        return arrow;
    }
    int button = ReadMenuButton(pad);
    if (button != 0) {
        return button;
    }
    return rightStick;
}
#endif

static int GetShellGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_A])) {
        return '\r';
    }
    if (WasPressed(pad.channels[GPAD_B])) {
        return '\x1b';
    }
    if (WasPressed(pad.channels[GPAD_START])) {
        return '\r';
    }
    if (GamepadButtonFired(0, GPAD_DPAD_UP)) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_DOWN)) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_LEFT)) {
        return INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_RIGHT)) {
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    if (GamepadButtonFired(0, GPAD_LEFT_Y)) {
        return pad.channels[GPAD_LEFT_Y].value > 0.0f ? INPUT_KEY_VIRTUAL + VK_UP : INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (GamepadButtonFired(0, GPAD_LEFT_X)) {
        return pad.channels[GPAD_LEFT_X].value > 0.0f ? INPUT_KEY_VIRTUAL + VK_RIGHT : INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    return FirstPressedChannel(pad);
}

static int GetMenuGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_A])) {
        return '\r';
    }
    if (WasPressed(pad.channels[GPAD_B])) {
        return '\x1b';
    }
    if (WasPressed(pad.channels[GPAD_START])) {
        return 'P';
    }
    if (GamepadButtonFired(0, GPAD_LEFT_TRIGGER)) {
        return INPUT_KEY_VIRTUAL + VK_END;
    }
    if (GamepadButtonFired(0, GPAD_RIGHT_TRIGGER)) {
        return INPUT_KEY_VIRTUAL + VK_NEXT;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_UP)) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_DOWN)) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_LEFT)) {
        return INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_RIGHT)) {
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    if (GamepadButtonFired(0, GPAD_RIGHT_Y)) {
        if (pad.channels[GPAD_RIGHT_Y].value > 0.5) {
            return INPUT_KEY_VIRTUAL + VK_HOME;
        }
        if (pad.channels[GPAD_RIGHT_Y].value < -0.5) {
            return INPUT_KEY_VIRTUAL + VK_PRIOR;
        }
    }
    if (GamepadButtonFired(0, GPAD_LEFT_Y)) {
        if (pad.channels[GPAD_LEFT_Y].value > 0.5) {
            return INPUT_KEY_VIRTUAL + VK_UP;
        }
        if (pad.channels[GPAD_LEFT_Y].value < -0.5) {
            return INPUT_KEY_VIRTUAL + VK_DOWN;
        }
    }
    if (GamepadButtonFired(0, GPAD_LEFT_X)) {
        if (pad.channels[GPAD_LEFT_X].value > 0.5) {
            return INPUT_KEY_VIRTUAL + VK_RIGHT;
        }
        if (pad.channels[GPAD_LEFT_X].value < -0.5) {
            return INPUT_KEY_VIRTUAL + VK_LEFT;
        }
    }
    return FirstPressedChannel(pad);
}

static int GetMapGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_A]) || WasPressed(pad.channels[GPAD_B])) {
        return '\x1b';
    }
    if (WasPressed(pad.channels[GPAD_START])) {
        return 'P';
    }
    if (GamepadButtonFired(0, GPAD_LEFT_TRIGGER)) {
        return INPUT_KEY_VIRTUAL + VK_END;
    }
    if (GamepadButtonFired(0, GPAD_RIGHT_TRIGGER)) {
        return INPUT_KEY_VIRTUAL + VK_NEXT;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_UP)) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_DOWN)) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_LEFT)) {
        return INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    if (GamepadButtonFired(0, GPAD_DPAD_RIGHT)) {
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    if (GamepadButtonFired(0, GPAD_LEFT_Y)) {
        return pad.channels[GPAD_LEFT_Y].value > 0.0f ? INPUT_KEY_VIRTUAL + VK_UP : INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (GamepadButtonFired(0, GPAD_LEFT_X)) {
        return pad.channels[GPAD_LEFT_X].value > 0.0f ? INPUT_KEY_VIRTUAL + VK_RIGHT : INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    return FirstPressedChannel(pad);
}

#ifdef PIRATES_MODERN
int WithPlainPauseKey(const char* inputType, int key) {
    if (key != 'p') {
        return key;
    }
    static const char* const s_pauseScenes[] = {"Sail", "Battle", "Dance", "Duel", "Fight", "Sneak"};
    for (const char* scene : s_pauseScenes) {
        if (strcmp(inputType, scene) == 0) {
            return 'P';
        }
    }
    return key;
}

// A scene's Start: the pause menu, or, while the scene is paused by its Pause key (the keyboard's, or the keypad's
// Pause clicked), its pause key, which resumes it. The pad has no Pause key of its own, and the menu gives back the
// scene as paused as it found it, so a paused scene could not be resumed from the pad.
static int GetPadStartKey() {
    return (g_gameFlags & GF_Paused) ? 'P' : VK_ESCAPE;
}

// The channel went up since the previous read.
static bool WasReleased(const GamepadChannel& channel) {
    return channel.value == 0.0f && (unsigned int)channel.releaseTimeMs > g_gamepadPrevTimeMs;
}

// The pad's zoom, held: true when a level is due, one a sailing tick (sailing/SailingLoop.h's SAILING_TICK_MS, the
// original's frame), as the original meant to: it stepped a level per read, and GetRawInput reads once per window
// message, so the zoom jumped with bursts of messages; a level a drawn frame would zoom faster at higher frame rates.
// Held, a level each tick on average (the next one a tick after this one was due); pressed anew, at once.
static bool IsPadZoomStepDue(int zoomStep) {
    static double s_zoomNextMs;
    double nowMs = GetElapsedTimeMs();
    if (zoomStep == 0 || nowMs < s_zoomNextMs) {
        return false;
    }
    s_zoomNextMs = (nowMs - s_zoomNextMs < SAILING_TICK_MS ? s_zoomNextMs : nowMs) + SAILING_TICK_MS;
    return true;
}

// The way the triggers zoom (1: out, the right one), else the right stick pushed up (out, as on the map) or down.
static const float s_padZoomStick = 0.5f;
static int GetPadZoomStep(const GamepadInput& pad, bool rightStick) {
    int zoomStep = (pad.channels[GPAD_RIGHT_TRIGGER].value != 0.0f ? 1 : 0)
                   - (pad.channels[GPAD_LEFT_TRIGGER].value != 0.0f ? 1 : 0);
    if (zoomStep == 0 && rightStick) {
        float stick = pad.channels[GPAD_RIGHT_Y].value;
        zoomStep = stick > s_padZoomStick ? 1 : stick < -s_padZoomStick ? -1 : 0;
    }
    return zoomStep;
}

// The pad's extra buttons (platform/Gamepad.h's eGamepadExtraButton), where a pad has them, as the scene's keys: the
// keypad overlay and the scene's bare pause on the second pair of paddles; at sea and on land, a quick save on the
// right paddle and the map on the left one and on the touchpad's click. No quick load: a paddle is pressed by a
// hand shifting its grip (that is Back + RB). Share / Capture is left to the system.
enum ePadExtraKeys {
    PXK_SCENE = 0,    // pause only
    PXK_KEYPAD = 1,   // and the keypad overlay
    PXK_SAILING = 2,  // and the quick save and the map
};
static int GetPadExtraKey(int keys) {
    if (keys >= PXK_SAILING) {
        if (WasGamepadExtraPressed(GPX_RIGHT_PADDLE1)) {
            return 'S';
        }
        if (WasGamepadExtraPressed(GPX_LEFT_PADDLE1) || WasGamepadExtraPressed(GPX_TOUCHPAD)) {
            return INPUT_KEY_VIRTUAL + VK_F6;
        }
    }
    if (keys >= PXK_KEYPAD && WasGamepadExtraPressed(GPX_RIGHT_PADDLE2)) {
        return 'h';
    }
    if (WasGamepadExtraPressed(GPX_LEFT_PADDLE2)) {
        return 'P';
    }
    return 0;
}
#endif

static int GetDanceGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_A])) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (WasPressed(pad.channels[GPAD_B])) {
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    if (WasPressed(pad.channels[GPAD_X])) {
        return INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    if (WasPressed(pad.channels[GPAD_Y])) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (WasPressed(pad.channels[GPAD_START])) {
#ifdef PIRATES_MODERN
        // Start opens the pause menu in every scene (D27, D36): the dance's Escape does that too.
        return GetPadStartKey();
#else
        return 'P';
#endif
    }
    if (WasPressed(pad.channels[GPAD_DPAD_UP])) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_DOWN])) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_LEFT])) {
        return INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_RIGHT])) {
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    if (WasPressed(pad.channels[GPAD_LEFT_TRIGGER])) {
        return INPUT_KEY_VIRTUAL + VK_END;
    }
    if (WasPressed(pad.channels[GPAD_RIGHT_TRIGGER])) {
        return INPUT_KEY_VIRTUAL + VK_NEXT;
    }
    return FirstPressedChannel(pad);
}

#ifdef PIRATES_MODERN
// The spyglass on the pad. It is drawn at the cursor and looks at what is under it (sailing/SailingRender.cpp), so
// while it is up the right stick moves the cursor: HUD units a second with the stick all the way over, the same at
// every frame rate. The longest step is for the first read after a pause.
static const double s_padSpyglassSpeed = 320.0;
static const double s_padSpyglassMaxStepMs = 100.0;
static double s_padSpyglassX;
static double s_padSpyglassY;

// Where the pad brings it up: ahead of the party on land; at sea above the flagship, which is in the middle.
static void PlacePadSpyglass() {
    int left;
    int top;
    int width;
    int height;
    GetHudScreenRect(&left, &top, &width, &height);
    g_cursorX = left + width / 2;
    g_cursorY = top + ((g_gameFlags & GF_InLandingParty) ? height / 2 : height / 3);
}

static void MovePadSpyglass() {
    static double s_lastMs;
    double nowMs = GetElapsedTimeMs();
    double stepMs = nowMs - s_lastMs;
    s_lastMs = nowMs;
    float stickX = GetGamepadAnalogThumb(g_activeGamepadPort, GPAD_RIGHT_X);
    float stickY = GetGamepadAnalogThumb(g_activeGamepadPort, GPAD_RIGHT_Y);
    if (stickX == 0.0f && stickY == 0.0f) {
        return;
    }
    if (stepMs > s_padSpyglassMaxStepMs) {
        stepMs = s_padSpyglassMaxStepMs;
    }
    // The fractions are kept between reads, unless the cursor was moved by something else.
    if ((int)floor(s_padSpyglassX) != g_cursorX || (int)floor(s_padSpyglassY) != g_cursorY) {
        s_padSpyglassX = g_cursorX;
        s_padSpyglassY = g_cursorY;
    }
    int left;
    int top;
    int width;
    int height;
    GetHudScreenRect(&left, &top, &width, &height);
    double step = s_padSpyglassSpeed * stepMs / 1000.0;
    s_padSpyglassX = min(max(s_padSpyglassX + stickX * step, (double)left), (double)(left + width));
    s_padSpyglassY = min(max(s_padSpyglassY - stickY * step, (double)top), (double)(top + height));
    g_cursorX = (int)floor(s_padSpyglassX);
    g_cursorY = (int)floor(s_padSpyglassY);
}
#endif

// Also moves the cursor with the right stick and zooms with the triggers.
static int GetSailGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
#ifdef PIRATES_MODERN
    bool spyglassUp = (g_gameFlags & GF_Spyglass) != 0;
    if (spyglassUp) {
        MovePadSpyglass();
    }
    // Otherwise the right stick does not move the cursor: the pad has no pointer (the mouse's is hidden while the pad is in
    // use), so it moved a hover nobody saw, which lit the HUD's icons and the keypad's keys under it. It zooms, as on
    // the map.
#else
    g_cursorX += (int)(pad.channels[GPAD_RIGHT_X].value * 7.0f);
    g_cursorY += (int)(pad.channels[GPAD_RIGHT_Y].value * -7.0f);
    if (g_cursorX < 0) {
        g_cursorX = 0;
    }
    if (g_cursorY < 0) {
        g_cursorY = 0;
    }
    if (g_cursorX > g_interfaceWidth) {
        g_cursorX = g_interfaceWidth;
    }
    if (g_cursorY > g_interfaceHeight) {
        g_cursorY = g_interfaceHeight;
    }
#endif
#ifdef PIRATES_MODERN
    // The triggers (and the right stick) zoom a level a sailing tick (IsPadZoomStepDue). Not past where the camera
    // stops (CanStepSeaZoom): the levels beyond changed nothing on screen, and zooming back took as long to come
    // through them (up to a second, with the pad's deeper range).
    int zoomStep = GetPadZoomStep(pad, !spyglassUp);
    if (IsPadZoomStepDue(zoomStep) && CanStepSeaZoom(zoomStep)) {
        g_zoomLevel += zoomStep;
        g_zoomLevel = g_zoomLevel < ZOOM_LEVEL_MIN_GAMEPAD ? ZOOM_LEVEL_MIN_GAMEPAD
                      : g_zoomLevel > ZOOM_LEVEL_MAX     ? ZOOM_LEVEL_MAX
                                                          : g_zoomLevel;
    }
#else
    if (pad.channels[GPAD_LEFT_TRIGGER].value != 0.0f && --g_zoomLevel < ZOOM_LEVEL_MIN_GAMEPAD) {
        g_zoomLevel = ZOOM_LEVEL_MIN_GAMEPAD;
    }
    if (pad.channels[GPAD_RIGHT_TRIGGER].value != 0.0f && ++g_zoomLevel > ZOOM_LEVEL_MAX) {
        g_zoomLevel = ZOOM_LEVEL_MAX;
    }
#endif
    if (WasPressed(pad.channels[GPAD_START])) {
#ifdef PIRATES_MODERN
        // Start opens the pause menu, as Escape does in this scene (the Xbox's "Pause/Menu"); the original's 'P'
        // only froze the scene, which left a pad no way into the menu.
        return GetPadStartKey();
#else
        return 'P';
#endif
    }
    bool trigger = pad.channels[GPAD_LEFT_TRIGGER].value != 0.0f || pad.channels[GPAD_RIGHT_TRIGGER].value != 0.0f;
    if (WasPressed(pad.channels[GPAD_A])) {
#ifdef PIRATES_MODERN
        // On land the view's key is the spyglass too.
        if (trigger && (g_gameFlags & GF_InLandingParty) && !spyglassUp) {
            PlacePadSpyglass();
        }
#endif
        return trigger ? 'v' : ' ';
    }
    if (WasPressed(pad.channels[GPAD_B])) {
#ifdef PIRATES_MODERN
        // B the Quests tab (D53); the original's 'p' did nothing at sea.
        return trigger ? INPUT_KEY_VIRTUAL + VK_F6 : INPUT_KEY_GAMEPAD + GPAD_B;
#else
        return trigger ? INPUT_KEY_VIRTUAL + VK_F6 : 'p';
#endif
    }
    if (WasPressed(pad.channels[GPAD_X])) {
#ifdef PIRATES_MODERN
        // The original's 'x' with a trigger held is no key of the scene's: X attacks either way.
        return 'a';
#else
        return trigger ? 'x' : 'a';
#endif
    }
    if (g_gameFlags & GF_InLandingParty) {
        if (WasPressed(pad.channels[GPAD_Y])) {
            return 'r';
        }
    } else if (WasPressed(pad.channels[GPAD_Y])) {
        return '\t';
    }
#ifdef PIRATES_MODERN
    // Back (View) opens the map, as modern games have it (D36), in place of the Xbox's Black (RB); RB the fleet
    // page, beside LB's personal status (D39). Back held with LB is the quick save and with RB the quick load (the
    // keyboard's Shift+S and Shift+L): two buttons no hand presses together by accident. So Back opens the map as it
    // is let go, if neither was pressed meanwhile; only a Back that went down here counts (the one that closed the
    // map is let go here too).
    static bool s_bBackDownHere;
    static bool s_bBackChordUsed;
    if (WasPressed(pad.channels[GPAD_BACK])) {
        s_bBackDownHere = true;
        s_bBackChordUsed = false;
    }
    if (pad.channels[GPAD_BACK].value != 0.0f && s_bBackDownHere) {
        if (WasPressed(pad.channels[GPAD_WHITE])) {
            s_bBackChordUsed = true;
            return 'S';
        }
        if (WasPressed(pad.channels[GPAD_BLACK])) {
            s_bBackChordUsed = true;
            return 'L';
        }
    } else if (s_bBackDownHere) {
        s_bBackDownHere = false;
        if (WasReleased(pad.channels[GPAD_BACK]) && !s_bBackChordUsed) {
            return INPUT_KEY_VIRTUAL + VK_F6;
        }
    }
    if (WasPressed(pad.channels[GPAD_BLACK])) {
        return INPUT_KEY_VIRTUAL + VK_F2;
    }
#else
    if (WasPressed(pad.channels[GPAD_BLACK])) {
        return INPUT_KEY_VIRTUAL + VK_F6;
    }
#endif
    if (WasPressed(pad.channels[GPAD_WHITE])) {
        return INPUT_KEY_VIRTUAL + VK_F3;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_UP])) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_DOWN])) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
#ifdef PIRATES_MODERN
    // The pad's pause (D52): the keypad's Pause key. Start is the menu, as in every scene.
    if (WasPressed(pad.channels[GPAD_DPAD_LEFT])) {
        return 'P';
    }
#endif
    if (WasPressed(pad.channels[GPAD_RIGHT_THUMB])) {
#ifdef PIRATES_MODERN
        if (!spyglassUp) {
            PlacePadSpyglass();
        }
#endif
        return 's';
    }
#ifdef PIRATES_MODERN
    // L3 shows and hides the keypad (the keyboard's 'h'). The original's 'w' for both triggers is no key of the
    // scene's, and the triggers zoom.
    if (WasPressed(pad.channels[GPAD_LEFT_THUMB])) {
        return 'h';
    }
    int extraKey = GetPadExtraKey(PXK_SAILING);
    if (extraKey != 0) {
        return extraKey;
    }
#else
    if (TriggerChordPressed(pad)) {
        return 'w';
    }
#endif
    return FirstPressedChannel(pad);
}

static int GetBattleGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_START])) {
#ifdef PIRATES_MODERN
        // Start opens the pause menu, as Escape does in this scene (the Xbox's "Pause/Menu"); the original's 'P'
        // only froze the scene, which left a pad no way into the menu.
        return GetPadStartKey();
#else
        return 'P';
#endif
    }
    if (WasPressed(pad.channels[GPAD_A])) {
        return ' ';
    }
    if (WasPressed(pad.channels[GPAD_B])) {
        return 'Q';
    }
    if (WasPressed(pad.channels[GPAD_X])) {
        return 'q';
    }
    if (WasPressed(pad.channels[GPAD_Y])) {
        return '/';
    }
    if (WasPressed(pad.channels[GPAD_BLACK])) {
        return 'v';
    }
#ifdef PIRATES_MODERN
    // The triggers zoom as at sea, within the battle's range (the keyboard's + and -). The d-pad sets the sails
    // (up full, down battle sails: the keypad's 8 and 2; Y still swaps them) and left is the bare pause, as at sea
    // (D52); L3 shows and hides the keypad. The original's 'x' on LB and 'w' for both triggers are no keys of the
    // battle's: LB has no job.
    int zoomStep = GetPadZoomStep(pad, true);
    if (IsPadZoomStepDue(zoomStep)) {
        g_zoomLevel += zoomStep;
        g_zoomLevel = g_zoomLevel < ZOOM_LEVEL_MIN ? ZOOM_LEVEL_MIN : g_zoomLevel > ZOOM_LEVEL_MAX ? ZOOM_LEVEL_MAX : g_zoomLevel;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_UP])) {
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_DOWN])) {
        return INPUT_KEY_VIRTUAL + VK_DOWN;
    }
    if (WasPressed(pad.channels[GPAD_DPAD_LEFT])) {
        return 'P';
    }
    if (WasPressed(pad.channels[GPAD_LEFT_THUMB])) {
        return 'h';
    }
    int extraKey = GetPadExtraKey(PXK_KEYPAD);
    if (extraKey != 0) {
        return extraKey;
    }
#else
    if (WasPressed(pad.channels[GPAD_WHITE])) {
        return 'x';
    }
    if (TriggerChordPressed(pad)) {
        return 'w';
    }
#endif
    return FirstPressedChannel(pad);
}

// A with the left stick pushed: the numeric keypad's direction keys, by the stick's octant.
static int GetFightGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_START])) {
#ifdef PIRATES_MODERN
        // Start opens the pause menu, as Escape does in this scene (the Xbox's "Pause/Menu"); the original's 'P'
        // only froze the scene, which left a pad no way into the menu.
        return GetPadStartKey();
#else
        return 'P';
#endif
    }
    if (WasPressed(pad.channels[GPAD_A])
        && (fabs(pad.channels[GPAD_LEFT_X].value) > 0.5f || fabs(pad.channels[GPAD_LEFT_Y].value) > 0.5f)) {
        float x = pad.channels[GPAD_LEFT_X].value;
        float y = pad.channels[GPAD_LEFT_Y].value;
        if (x > 0.35f) {
            if (y > 0.35f) {
                return INPUT_KEY_VIRTUAL + VK_PRIOR;
            }
            if (y < -0.35f) {
                return INPUT_KEY_VIRTUAL + VK_NEXT;
            }
            return INPUT_KEY_VIRTUAL + VK_RIGHT;
        }
        if (x < -0.35f) {
            if (y > 0.35f) {
                return INPUT_KEY_VIRTUAL + VK_HOME;
            }
            if (y < -0.35f) {
                return INPUT_KEY_VIRTUAL + VK_END;
            }
            return INPUT_KEY_VIRTUAL + VK_LEFT;
        }
        if (y > 0.35f) {
            return INPUT_KEY_VIRTUAL + VK_UP;
        }
        if (y < -0.35f) {
            return INPUT_KEY_VIRTUAL + VK_DOWN;
        }
        return INPUT_KEY_VIRTUAL + VK_UP;
    }
    if (WasPressed(pad.channels[GPAD_X])) {
        return 'f';
    }
    if (WasPressed(pad.channels[GPAD_Y])) {
        return ' ';
    }
#ifdef PIRATES_MODERN
    // RB the next target for the ranged attack, the keyboard's Tab: the pad had no way to change it (D39).
    if (WasPressed(pad.channels[GPAD_BLACK])) {
        return '\t';
    }
    // The rest of the keyboard's orders: LB the next unit ('n'), R3 centres the view on the unit ('c'), the d-pad up
    // the close view ('v'), down the grid ('g'), left the bare pause, L3 the keypad ('h'). B is the retreat, which
    // the battle asks about first (land/LandBattleLoop.cpp takes the button itself). A held LT is the keyboard's
    // Shift and a held RT its Ctrl (land/LandBattleSetup.h's IsLandShiftHeld), so RT with A turns the unit where it
    // stands; the original's 'w' for both triggers is no key of the battle's.
    if (WasPressed(pad.channels[GPAD_WHITE])) {
        return 'n';
    }
    if (WasPressed(pad.channels[GPAD_RIGHT_THUMB])) {
        return 'c';
    }
    if (WasPressed(pad.channels[GPAD_DPAD_UP])) {
        return 'v';
    }
    if (WasPressed(pad.channels[GPAD_DPAD_DOWN])) {
        return 'g';
    }
    if (WasPressed(pad.channels[GPAD_DPAD_LEFT])) {
        return 'P';
    }
    if (WasPressed(pad.channels[GPAD_LEFT_THUMB])) {
        return 'h';
    }
    int extraKey = GetPadExtraKey(PXK_KEYPAD);
    if (extraKey != 0) {
        return extraKey;
    }
#else
    if (TriggerChordPressed(pad)) {
        return 'w';
    }
#endif
    return FirstPressedChannel(pad);
}

// A, B and X are the numeric keypad's three columns; up or down (the d-pad or the left stick) picks the row.
static int GetDuelGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
    if (WasPressed(pad.channels[GPAD_START])) {
#ifdef PIRATES_MODERN
        // Start opens the pause menu, as Escape does in this scene (the Xbox's "Pause/Menu"); the original's 'P'
        // only froze the scene, which left a pad no way into the menu.
        return GetPadStartKey();
#else
        return 'P';
#endif
    }
    bool up = pad.channels[GPAD_DPAD_UP].value != 0.0f || pad.channels[GPAD_LEFT_Y].value > 0.0f;
    bool down = pad.channels[GPAD_DPAD_DOWN].value != 0.0f || pad.channels[GPAD_LEFT_Y].value < 0.0f;
#ifdef PIRATES_MODERN
    // The chord's grace: a button and a direction pressed together are the chord in either order. A button pressed
    // with no direction held waits up to g_duelChordMs for one; a direction let go less than g_duelChordMs before the
    // button still counts. The original took the direction held at the button's press only, so a button a frame
    // ahead of the direction gave the middle row's move (a thrust for a chop); g_duelChordMs 0 keeps that.
    const unsigned int DUEL_CHORD_MS = (unsigned int)g_duelChordMs;
    static int s_pendingColumn = -1;  // 0 A, 1 B, 2 X: pressed, waiting for a direction
    static unsigned int s_pendingSinceMs;
    static unsigned int s_upSeenMs;
    static unsigned int s_downSeenMs;
    static const int s_duelKeys[3][3] = {
        // up, middle, down
        {INPUT_KEY_VIRTUAL + VK_HOME, INPUT_KEY_VIRTUAL + VK_LEFT, INPUT_KEY_VIRTUAL + VK_END},
        {INPUT_KEY_VIRTUAL + VK_UP, INPUT_KEY_VIRTUAL + VK_CLEAR, INPUT_KEY_VIRTUAL + VK_DOWN},
        {INPUT_KEY_VIRTUAL + VK_PRIOR, INPUT_KEY_VIRTUAL + VK_RIGHT, INPUT_KEY_VIRTUAL + VK_NEXT},
    };
    if (DUEL_CHORD_MS != 0) {
        unsigned int nowMs = (unsigned int)GetElapsedTimeMs();  // whole ms: the chord window is tens of ms
        auto chord = [nowMs](int column, int row) {
            if (g_bHeadlessTest) {
                char text[64];
                sprintf(text, "headless: duel chord %c%c at %u\n", "ABX"[column], "U-D"[row], nowMs);
                OutputDebugStringA(text);
            }
            return s_duelKeys[column][row];
        };
        if (up) {
            s_upSeenMs = nowMs;
        }
        if (down) {
            s_downSeenMs = nowMs;
        }
        bool upRecent = up || (s_upSeenMs != 0 && nowMs - s_upSeenMs <= DUEL_CHORD_MS);
        bool downRecent = down || (s_downSeenMs != 0 && nowMs - s_downSeenMs <= DUEL_CHORD_MS);
        int pressedColumn = WasPressed(pad.channels[GPAD_A])   ? 0
                            : WasPressed(pad.channels[GPAD_B]) ? 1
                            : WasPressed(pad.channels[GPAD_X]) ? 2
                                                               : -1;
        if (s_pendingColumn >= 0 && nowMs - s_pendingSinceMs > 500) {
            s_pendingColumn = -1;  // left from a duel that ended before it was read again
        }
        if (s_pendingColumn >= 0) {
            int column = s_pendingColumn;
            if (up || down) {
                s_pendingColumn = pressedColumn;  // a second button starts its own wait
                s_pendingSinceMs = nowMs;
                return chord(column, up ? 0 : 2);
            }
            if (pressedColumn >= 0 || nowMs - s_pendingSinceMs >= DUEL_CHORD_MS) {
                s_pendingColumn = pressedColumn;
                s_pendingSinceMs = nowMs;
                return chord(column, 1);
            }
            return 0;
        }
        if (pressedColumn >= 0) {
            if (upRecent || downRecent) {
                return chord(pressedColumn, upRecent && (!downRecent || s_upSeenMs >= s_downSeenMs) ? 0 : 2);
            }
            s_pendingColumn = pressedColumn;
            s_pendingSinceMs = nowMs;
            return 0;
        }
    }
#endif
    if (WasPressed(pad.channels[GPAD_A])) {
        if (up) {
            return INPUT_KEY_VIRTUAL + VK_HOME;
        }
        return down ? INPUT_KEY_VIRTUAL + VK_END : INPUT_KEY_VIRTUAL + VK_LEFT;
    }
    if (WasPressed(pad.channels[GPAD_B])) {
        if (up) {
            return INPUT_KEY_VIRTUAL + VK_UP;
        }
        return down ? INPUT_KEY_VIRTUAL + VK_DOWN : INPUT_KEY_VIRTUAL + VK_CLEAR;
    }
    if (WasPressed(pad.channels[GPAD_X])) {
        if (up) {
            return INPUT_KEY_VIRTUAL + VK_PRIOR;
        }
        return down ? INPUT_KEY_VIRTUAL + VK_NEXT : INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    if (TriggerChordPressed(pad)) {
        return INPUT_KEY_VIRTUAL + VK_RIGHT;
    }
    return FirstPressedChannel(pad);
}

static int GetSneakGamepadKey() {
    const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
#ifndef PIRATES_MODERN
    // No keys of the scene's: left out of the modern build's map, which names every button it takes.
    if (WasPressed(pad.channels[GPAD_A])) {
        return ' ';
    }
    if (WasPressed(pad.channels[GPAD_BLACK])) {
        return 'F';
    }
    if (WasPressed(pad.channels[GPAD_WHITE])) {
        return 'z';
    }
#endif
    if (WasPressed(pad.channels[GPAD_START])) {
#ifdef PIRATES_MODERN
        // Start opens the pause menu, as Escape does in this scene (the Xbox's "Pause/Menu"); the original's 'P'
        // only froze the scene, which left a pad no way into the menu.
        return GetPadStartKey();
#else
        return 'P';
#endif
    }
#ifdef PIRATES_MODERN
    // The bare pause on the d-pad's left, as at sea (D52). The original's 'w' for both triggers is no key here.
    if (WasPressed(pad.channels[GPAD_DPAD_LEFT])) {
        return 'P';
    }
    int extraKey = GetPadExtraKey(PXK_SCENE);
    if (extraKey != 0) {
        return extraKey;
    }
#else
    if (TriggerChordPressed(pad)) {
        return 'w';
    }
#endif
    return FirstPressedChannel(pad);
}

static int MapGamepadKey(const char* inputType);

#ifdef PIRATES_MODERN
// The map's key, the press under it marked given out (s_gamepadTaken).
static int TakeGamepadKey(const char* inputType) {
    s_bGamepadTaking = true;
    s_pGamepadLastPress = NULL;
    int key = MapGamepadKey(inputType);
    s_bGamepadTaking = false;
    if (key != 0) {
        if (s_pGamepadLastPress != NULL && s_gamepadTakenCount < GAMEPAD_CHANNEL_COUNT) {
            s_gamepadTaken[s_gamepadTakenCount++] = s_pGamepadLastPress;
        } else {
            s_bGamepadPollSpent = true;
        }
    }
    return key;
}
#endif

static int GetGamepadKey(const char* inputType) {
#ifdef PIRATES_MODERN
    if (s_bInputFlushing) {
        return 0;
    }
#endif
    // A second read in the same tick polls the pads again.
    int port = g_activeGamepadPort;
#ifdef PIRATES_MODERN
    // ... once the last poll's presses have all been given out.
    if (s_gamepadReadTick[port] == g_inputLogTimerCounter && !s_bGamepadPollSpent) {
        int key = TakeGamepadKey(inputType);
        if (key != 0) {
            return key;
        }
    }
#endif
    if (s_gamepadReadTick[port] == g_inputLogTimerCounter) {
        UpdateGamepads(false);
        g_activeGamepadPort = port;
    }
    s_gamepadReadTick[port] = g_inputLogTimerCounter;
#ifdef PIRATES_MODERN
    s_gamepadTakenCount = 0;
    s_bGamepadPollSpent = false;
    return TakeGamepadKey(inputType);
#else
    return MapGamepadKey(inputType);
#endif
}

static int MapGamepadKey(const char* inputType) {
    if (inputType != NULL) {
        if (_stricmp(inputType, "Shell") == 0) {
            return GetShellGamepadKey();
        }
        if (_stricmp(inputType, "Menu") == 0) {
#ifdef PIRATES_MODERN
            return GetModernMenuGamepadKey();
#else
            return GetMenuGamepadKey();
#endif
        }
        if (_stricmp(inputType, "Map") == 0) {
#ifdef PIRATES_MODERN
            return GetModernMapGamepadKey();
#else
            return GetMapGamepadKey();
#endif
        }
        if (_stricmp(inputType, "Duel") == 0) {
            return GetDuelGamepadKey();
        }
    }
    if (IsInputType(inputType, "Sail")) {
        return GetSailGamepadKey();
    }
    if (IsInputType(inputType, "Sneak")) {
        return GetSneakGamepadKey();
    }
    if (IsInputType(inputType, "Dance")) {
        return GetDanceGamepadKey();
    }
    if (IsInputType(inputType, "Fight")) {
        return GetFightGamepadKey();
    }
    if (IsInputType(inputType, "Battle")) {
        return GetBattleGamepadKey();
    }
    return FirstPressedChannel(g_gamepads.pads[g_activeGamepadPort]);
}

// ---- Axes

bool IsInputActive(int key, const char* inputType) {
    return GetInputAxis(key, inputType) != 0.0f;
}

// The virtual key the user bound to key for inputType.
static int GetBoundKey(int key, const char* inputType) {
    if (inputType != NULL && g_gameKeyToBoundKey != NULL) {
        char name[256];
        sprintf(name, "%s_%03X", inputType, key);
        g_gameKeyToBoundKey->GetAt(name, key);
    }
    if (key < INPUT_KEY_VIRTUAL) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        key = SdlVkKeyScan((CHAR)key);
#else
        key = VkKeyScanA((CHAR)key);
#endif
    }
    return key & 0xff;
}

#ifdef PIRATES_MODERN
// The WASD key map binds the arrows' held reads to letters, which takes them off the arrow keys and the number pad
// (Num Lock is kept off, so its 8 4 6 2 are the arrows); in that scheme they are read as well.
static bool IsArrowHeldBesides(int arrow) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    return g_controlScheme == CTRL_SCHEME_Wasd && SdlKeyState(arrow) < 0;
#else
    return g_controlScheme == CTRL_SCHEME_Wasd && GetAsyncKeyState(arrow) < 0;
#endif
}
#endif

#ifdef PIRATES_MODERN
// The scenes that take the left stick as an amount (the helm at sea and in a ship battle, walking on land and
// sneaking, the map's scroll): they read it with the analog dead zone (platform/Gamepad.h's GamepadDeadZoneShape).
// The others ask whether it is pushed, and get the channel's digital read.
static bool IsAnalogInputType(const char* inputType) {
    static const char* const s_analogTypes[] = {"Sail", "Battle", "Sneak", "Map"};
    for (const char* type : s_analogTypes) {
        if (IsInputType(inputType, type)) {
            return true;
        }
    }
    return false;
}
#endif

float GetInputAxis(int key, const char* inputType) {
    if (key == INPUT_AXIS_X) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        if (SdlKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_RIGHT, inputType)) < 0) {
#else
        if (GetAsyncKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_RIGHT, inputType)) < 0) {
#endif
            return 1.0f;
        }
#ifdef PIRATES_MODERN
        if (IsArrowHeldBesides(VK_RIGHT)) {
            return 1.0f;
        }
#endif
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        if (SdlKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_LEFT, inputType)) < 0) {
#else
        if (GetAsyncKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_LEFT, inputType)) < 0) {
#endif
            return -1.0f;
        }
#ifdef PIRATES_MODERN
        if (IsArrowHeldBesides(VK_LEFT)) {
            return -1.0f;
        }
#endif
        if (s_mouseButtons != 0) {
            int region = HitTestClickRegions(g_clickX, g_clickY);
            if (region == KEYPAD_REGION_LEFT) {
                return -1.0f;
            }
            if (region == KEYPAD_REGION_RIGHT) {
                return 1.0f;
            }
        }
#ifdef PIRATES_MODERN
        if (IsAnalogInputType(inputType)) {
            return GetGamepadAnalogThumb(g_activeGamepadPort, GPAD_LEFT_X);
        }
#endif
        return g_gamepads.pads[g_activeGamepadPort].channels[GPAD_LEFT_X].value;
    }
    if (key == INPUT_AXIS_Y) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        if (SdlKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_UP, inputType)) < 0) {
#else
        if (GetAsyncKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_UP, inputType)) < 0) {
#endif
            return 1.0f;
        }
#ifdef PIRATES_MODERN
        if (IsArrowHeldBesides(VK_UP)) {
            return 1.0f;
        }
#endif
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        if (SdlKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_DOWN, inputType)) < 0) {
#else
        if (GetAsyncKeyState(GetBoundKey(INPUT_KEY_VIRTUAL + VK_DOWN, inputType)) < 0) {
#endif
            return -1.0f;
        }
#ifdef PIRATES_MODERN
        if (IsArrowHeldBesides(VK_DOWN)) {
            return -1.0f;
        }
#endif
        if (s_mouseButtons != 0) {
            int region = HitTestClickRegions(g_clickX, g_clickY);
            if (region == KEYPAD_REGION_DOWN) {
                return -1.0f;
            }
            if (region == KEYPAD_REGION_UP) {
                return 1.0f;
            }
        }
#ifdef PIRATES_MODERN
        if (IsAnalogInputType(inputType)) {
            return GetGamepadAnalogThumb(g_activeGamepadPort, GPAD_LEFT_Y);
        }
#endif
        return g_gamepads.pads[g_activeGamepadPort].channels[GPAD_LEFT_Y].value;
    }
    if (key == INPUT_KEY_VIRTUAL + VK_UP) {
        float value = GetInputAxis(INPUT_AXIS_Y, inputType);
        return value > 0.0f ? value : 0.0f;
    }
    if (key == INPUT_KEY_VIRTUAL + VK_RIGHT) {
        float value = GetInputAxis(INPUT_AXIS_X, inputType);
        return value > 0.0f ? value : 0.0f;
    }
    if (key == INPUT_KEY_VIRTUAL + VK_DOWN) {
        float value = GetInputAxis(INPUT_AXIS_Y, inputType);
        return value < 0.0f ? -value : 0.0f;
    }
    if (key == INPUT_KEY_VIRTUAL + VK_LEFT) {
        float value = GetInputAxis(INPUT_AXIS_X, inputType);
        return value < 0.0f ? -value : 0.0f;
    }
    if (key == INPUT_KEY_VIRTUAL + VK_SHIFT) {
        const GamepadInput& pad = g_gamepads.pads[g_activeGamepadPort];
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
        if (SdlKeyState(VK_SHIFT) < 0 || pad.channels[GPAD_LEFT_TRIGGER].value != 0.0f
#else
        if (GetAsyncKeyState(VK_SHIFT) < 0 || pad.channels[GPAD_LEFT_TRIGGER].value != 0.0f
#endif
            || pad.channels[GPAD_RIGHT_TRIGGER].value != 0.0f) {
            return 1.0f;
        }
        return 0.0f;
    }
    if (key < INPUT_KEY_GAMEPAD) {
        return 0.0f;
    }
    if (key < INPUT_KEY_VIRTUAL) {
        return g_gamepads.pads[g_activeGamepadPort].channels[key - INPUT_KEY_GAMEPAD].value;
    }
    if (key > INPUT_KEY_VIRTUAL + 0xff) {
        return 0.0f;
    }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (SdlKeyState(key - INPUT_KEY_VIRTUAL) < 0) {
#else
    if (GetAsyncKeyState(key - INPUT_KEY_VIRTUAL) < 0) {
#endif
        return 1.0f;
    }
    return 0.0f;
}

// ---- The input read

static void ShowKeyHistory(int key) {
    if (!OutputMenuRemarksF(RL_Detail, NULL)) {
        return;
    }
    if (key != 0) {
        s_keyHistory[s_keyHistoryEnd] = (unsigned char)key;
        if (++s_keyHistoryEnd >= KEY_HISTORY_LENGTH) {
            s_keyHistoryEnd = 0;
        }
        s_keyHistory[s_keyHistoryEnd] = 0;
    }
    char line[99] = "";
    for (int i = 0; i < KEY_HISTORY_LENGTH; i++) {
        char hex[4] = "   ";
        if (s_keyHistory[i] > 15) {
            _itoa(s_keyHistory[i], hex, 16);
            hex[2] = ' ';
        }
        strcat(line + i * 3, hex);
    }
    g_hudModelCount = DEBUG_TEXT_SIZE;
    DrawHudText(NULL, line, 20, 20, DEBUG_TEXT_SIZE, -1, HUD_ALIGN_LEFT, -1, 0);
    g_hudModelCount = 0;
}

// The arrow keys (Shift + up or down: up), the left mouse button (turns) and the right one (forward and back) move
// the free camera.
static void UpdateFreeCamera() {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (SdlKeyState(VK_LBUTTON) != 0) {
#else
    if (GetAsyncKeyState(VK_LBUTTON) != 0) {
#endif
        g_freeCameraAngles[0] += DegreesToHeading((g_cursorX - s_freeCameraLastX) / 2);
        g_freeCameraAngles[1] += DegreesToHeading((g_cursorY - s_freeCameraLastY) / 2);
    }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (SdlKeyState(VK_RBUTTON) != 0) {
#else
    if (GetAsyncKeyState(VK_RBUTTON) != 0) {
#endif
        NiPoint3 forward;
        g_spCamera->GetRotate().GetCol(0, forward);
        float dy = (float)(g_cursorY - s_freeCameraLastY);
        g_freeCameraPosition -= forward * dy * 2.0f;
    }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    if (SdlKeyState(VK_UP) != 0) {
        if (SdlKeyState(VK_SHIFT) != 0) {
#else
    if (GetAsyncKeyState(VK_UP) != 0) {
        if (GetAsyncKeyState(VK_SHIFT) != 0) {
#endif
            g_freeCameraPosition.z += FREE_CAMERA_STEP;
        } else {
            NiPoint3 forward;
            g_spCamera->GetRotate().GetCol(0, forward);
            g_freeCameraPosition += forward * FREE_CAMERA_STEP * 2.0f;
        }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    } else if (SdlKeyState(VK_DOWN) != 0) {
        if (SdlKeyState(VK_SHIFT) != 0) {
#else
    } else if (GetAsyncKeyState(VK_DOWN) != 0) {
        if (GetAsyncKeyState(VK_SHIFT) != 0) {
#endif
            g_freeCameraPosition.z += FREE_CAMERA_STEP;
        } else {
            NiPoint3 forward;
            g_spCamera->GetRotate().GetCol(0, forward);
            g_freeCameraPosition -= forward * FREE_CAMERA_STEP * 2.0f;
        }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    } else if (SdlKeyState(VK_LEFT) != 0) {
#else
    } else if (GetAsyncKeyState(VK_LEFT) != 0) {
#endif
        NiPoint3 right;
        g_spCamera->GetRotate().GetCol(2, right);
        g_freeCameraPosition -= right * FREE_CAMERA_STEP * 2.0f;
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
    } else if (SdlKeyState(VK_RIGHT) != 0) {
#else
    } else if (GetAsyncKeyState(VK_RIGHT) != 0) {
#endif
        NiPoint3 right;
        g_spCamera->GetRotate().GetCol(2, right);
        g_freeCameraPosition += right * FREE_CAMERA_STEP * 2.0f;
    }
    s_freeCameraLastX = g_cursorX;
    s_freeCameraLastY = g_cursorY;
}

int GetRawInput(const char* inputType) {
#ifdef PIRATES_MODERN
    // A pad pulled out while in use stops the game here with a message (platform/Gamepad.h).
    RunGamepadDisconnectPause();
#endif
    int messages = 1;
    int reads = 0;
    for (;;) {
        if (g_bQuitting) {
            return 0;
        }
        MSG msg;
        for (;;) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
            if (SdlPollMessage(&msg)) {
#else
            if (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
#endif
                if (msg.message == WM_QUIT) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
                    SdlPostQuit(msg.wParam);
#else
                    PostQuitMessage(msg.wParam);
#endif
                    return 0;
                }
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
                WndProc(msg.hwnd, msg.message, msg.wParam, msg.lParam);
#else
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
#endif
                messages++;
            }
            if (!g_app.m_bLoggedOff) {
                break;
            }
            if (!g_bQuitting) {
#if defined(PIRATES_LINUX) || defined(PIRATES_MACOS)
                SdlWaitMessage();
#else
                WaitMessage();
#endif
            }
            if (!g_app.m_bLoggedOff || g_bQuitting) {
                break;
            }
        }
#ifdef PIRATES_MODERN
        // The cheat console, opened by the message just pumped, stands the game still until it closes; what was
        // typed or clicked meanwhile was the console's.
        if (RunConsoleIfRequested(inputType)) {
            s_mouseClick = 0;
            g_lastCharTyped = 0;
            g_lastVKeyPressed = 0;
            return 0;
        }
#endif
        g_clickX = s_mouseDownX;
        g_clickY = s_mouseDownY;
        g_clickButton = s_mouseClick;
        g_mouseButtons = s_mouseButtons;
        g_clickShift = s_mouseShift;
        g_clickCtrl = s_mouseCtrl;
        s_mouseClick = 0;
        int gamepadKey = GetGamepadKey(inputType);
#ifdef PIRATES_MODERN
        s_bLastInputGamepad = gamepadKey != 0;
        // The scene read last is the one the options' Controller Layout page opens on (ui/ControlsPage.h).
        NoteControlsScene(inputType);
#endif
        int typed = g_lastCharTyped;
        int pressed = g_lastVKeyPressed;
        g_lastCharTyped = 0;
        g_lastVKeyPressed = 0;
        int region = 0;
        if (g_clickButton & (MOUSE_BUTTON_LEFT | MOUSE_BUTTON_RIGHT)) {
            region = HitTestClickRegions(g_clickX, g_clickY) + 1;
        }
        UpdateFreeCamera();
        ShowKeyHistory(gamepadKey);
        if (g_bEnableDebugKeys) {
            if (typed == DEBUG_KEY_LIST_TEXTURES) {
                if (g_pBackgroundStream != NULL) {
                    g_pBackgroundStream->GetTexturePalette();
                    ListSourceTextures(true, NULL, NULL);
                }
            } else if (typed == DEBUG_KEY_TEXTURE_STATS) {
                g_bShowTextureStats = !g_bShowTextureStats;
            } else if (typed == DEBUG_KEY_MEMORY_STATS) {
                g_bShowMemoryStats = !g_bShowMemoryStats;
            } else if (typed == DEBUG_KEY_FPS) {
                g_bShowFPS = !g_bShowFPS;
            } else if (typed == DEBUG_KEY_BUILD_VERSION) {
                g_bShowBuildVersion = !g_bShowBuildVersion;
            } else if (typed == DEBUG_KEY_VOICE_STATS) {
                g_bShow2D3DStreamStats = !g_bShow2D3DStreamStats;
            } else if (typed == DEBUG_KEY_RELOAD_LIGHTING) {
                g_pAdvancedLighting->LoadSettings("Data\\AdvancedLighting.ini", "GLOBAL");
            } else if (typed == DEBUG_KEY_LOAD_PEDIA_TITLES) {
                g_pedia.LoadTitles();
#ifdef PIRATES_MODERN
            } else if (typed == DEBUG_KEY_MUSIC_TRACE) {
                GoldMusicTrace("key");
#endif
            }
        }
        if (gamepadKey != 0) {
            return gamepadKey;
        }
        if (typed != 0) {
            return typed;
        }
        if (region != 0) {
            return INPUT_KEY_REGION + region - 1;
        }
        if (pressed != 0) {
            return INPUT_KEY_VIRTUAL + pressed;
        }
        if (++reads >= messages) {
            return 0;
        }
    }
}

// ---- KeyMap.ini

// isdigit for a char that may be negative (the CRT's table takes 0..255).
static __declspec(noinline) int IsDigitCharOutOfLine(int c) {
    if (c >= -128 && c < 256) {
        return isdigit(c & 0xff);
    }
    return 0;
}

static bool IsSpaceOrNul(int c) {
    if (c == 0) {
        return true;
    }
    if (c >= -128 && c < 256 && isspace(c & 0xff)) {
        return true;
    }
    return false;
}

// A key name: a printable character, "space", "numN" (the numeric keypad with Num Lock off) or "keyN" (GetRawInput's
// code N). 0 for anything else.
static int ParseKeyName(const char* name) {
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    int c = name[0];
    if (c >= -128 && c < 256 && isprint(c & 0xff) && IsSpaceOrNul(name[1])) {
        return name[0];
    }
    if (_strnicmp(name, "space", 5) == 0 && IsSpaceOrNul(name[5])) {
        return ' ';
    }
    if (_strnicmp(name, "num", 3) == 0 && IsDigitCharOutOfLine(name[3]) && IsSpaceOrNul(name[4])) {
        return s_numpadKeys[name[3] - '0'];
    }
    if (_strnicmp(name, "key", 3) == 0 && IsDigitCharOutOfLine(name[3])) {
        return atoi(name + 3);
    }
    return 0;
}

// Each [group] is an input type; a line <anything>_<key> = <bound key> binds the bound key to the game's key.
// g_boundKeyToGameKey takes "<group>_<bound key>" to the game's key, g_gameKeyToBoundKey "<group>_<game's key>" to the bound key.
static void LoadKeyMapFile(const char* path) {
    g_boundKeyToGameKey = new NiTStringMap<int>(KEY_MAP_HASH_SIZE);
    g_gameKeyToBoundKey = new NiTStringMap<int>(KEY_MAP_HASH_SIZE);
    IniFile ini;
    if (ini.Load(path)) {
        int groupCount = ini.m_groups.GetSize();
        for (int i = 0; i < groupCount; i++) {
            char group[512];
            if (i >= 0 && i < (int)ini.m_groups.GetSize()) {
                strcpy(group, ini.m_groups.GetAt(i)->name.m_chars);
            }
            NiTArray<IniKey*>* keys = ini.SetGroup(group) ? &ini.m_current->keys : NULL;
            for (unsigned int k = 0; k < keys->GetSize(); k++) {
                IniKey* key = keys->GetAt(k);
                const char* bound = key->value.m_chars;
                const char* separator = strrchr(key->name.m_chars, '_');
                if (separator != NULL) {
                    int gameKey = ParseKeyName(separator + 1);
                    int boundKey = ParseKeyName(bound);
                    if (gameKey != 0 && boundKey != 0) {
                        char name[64];
                        sprintf(name, "%s_%03X", group, boundKey);
                        g_boundKeyToGameKey->SetAt(name, gameKey);
                        sprintf(name, "%s_%03X", group, gameKey);
                        g_gameKeyToBoundKey->SetAt(name, boundKey);
                    }
                }
            }
        }
    }
}

void LoadKeyMaps() {
    String path;
#ifdef PIRATES_MODERN
    // The WASD map is one file for every language: the user's copy in the user's game directory when there is one,
    // else the release's beside the exe, read where it is (never copied).
    if (g_controlScheme == CTRL_SCHEME_Wasd) {
        path = GetUserGameDirectory() + s_wasdKeyMapFile;
        if (!DoesPathExist(path.m_chars)) {
            char exePath[MAX_PATH];
            DWORD length = GetModuleFileNameA(NULL, exePath, MAX_PATH);
            char* separator = length != 0 && length < MAX_PATH ? strrchr(exePath, '\\') : NULL;
            if (separator != NULL) {
                separator[1] = '\0';
                path = exePath;
                path += s_wasdKeyMapFile;
            } else {
                path = s_wasdKeyMapFile;
            }
        }
        LoadKeyMapFile(path.m_chars);
        return;
    }
#endif
    path = GetUserGameDirectory() + "KeyMap.ini";
    if (!DoesPathExist(path.m_chars)) {
        FileStream file;
        String defaultPath;
        defaultPath = "KeyMap" + g_textFormatter.GetLanguageCode() + ".ini";
        unsigned long* data = ReadAssetFile(defaultPath.m_chars, FF_None);
#ifdef PIRATES_BUGFIX
        // The language's KeyMap file can be missing; the original writes through the NULL it gets back.
        if (data != NULL && file.Open(path.m_chars, FM_Write, FF_None, FILE_STREAM_BUFFER_SIZE) == FR_Ok) {
#else
        if (file.Open(path.m_chars, FM_Write, FF_None, FILE_STREAM_BUFFER_SIZE) == FR_Ok) {
#endif
            file.Write(data + 1, data[0]);
            file.Close();
        }
        if (data != NULL) {
            delete[] data;
        }
    }
    LoadKeyMapFile(path.m_chars);
}

#ifdef PIRATES_MODERN
void ReloadKeyMaps() {
    delete g_boundKeyToGameKey;
    delete g_gameKeyToBoundKey;
    g_boundKeyToGameKey = NULL;
    g_gameKeyToBoundKey = NULL;
    LoadKeyMaps();
}

void GetBoundKeyLabel(int gameKey, const char* inputType, char* label, size_t labelSize) {
    int key = gameKey;
    if (inputType != NULL && g_gameKeyToBoundKey != NULL) {
        char name[256];
        snprintf(name, sizeof(name), "%s_%03X", inputType, gameKey);
        g_gameKeyToBoundKey->GetAt(name, key);
    }
    if (key == ' ') {
        snprintf(label, labelSize, "Space");
    } else if (key > ' ' && key <= '~') {
        snprintf(label, labelSize, "%c", toupper(key));
    } else if (key >= INPUT_KEY_VIRTUAL + VK_F1 && key <= INPUT_KEY_VIRTUAL + VK_F12) {
        snprintf(label, labelSize, "F%d", key - (INPUT_KEY_VIRTUAL + VK_F1) + 1);
    } else if (labelSize != 0) {
        label[0] = '\0';
    }
}

bool WasRawInputFromGamepad() {
    return s_bLastInputGamepad;
}

bool DismissKeys::Accepts(int key) {
    if (!m_bArmed) {
        m_bArmed = true;
        m_armedTimeMs = GetTickCount();
        return false;
    }
    if (s_bLastInputGamepad) {
        // A gamepad button counts once, when it goes down. The "Menu" / "Shell" maps give A as Enter.
        return key == '\r' || key == INPUT_KEY_GAMEPAD + GPAD_A;
    }
    // Enter and Space come as their characters (WM_CHAR, after the key's own V+ code, which is ignored so that a
    // press counts once); numpad 5 (VK_CLEAR, Num Lock being off) has no character.
    if (key != '\r' && key != ' ' && key != INPUT_KEY_VIRTUAL + VK_CLEAR) {
        return false;
    }
    return !s_bKeyDownRepeat && (int)(s_keyDownTimeMs - m_armedTimeMs) >= 0;
}
#endif

// ---- Debug text

void DrawDebugTextF(int x, int y, const char* format, ...) {
    char text[256];
    va_list args;
    va_start(args, format);
    _vsnprintf(text, 250, format, args);
    DrawHudText(NULL, text, x, y, DEBUG_TEXT_SIZE, -1, HUD_ALIGN_LEFT, -1, 0);
}

// The heap figures the memory line shows; nothing fills them in this build, so they read 0.
struct DebugMemoryStats {
    unsigned int freeBlocks;
    unsigned int normalBlocks;
    unsigned int crtBlocks;
    unsigned int unused0C;
    unsigned int unused10;
    unsigned int freeBytes;
    unsigned int normalBytes;
    unsigned int crtBytes;
    unsigned int unused20;
    unsigned int unused24;
    unsigned int maxBytes;
    unsigned int allBytes;
};

// Frame rate over the last FPS_FRAMES frames of the input log's time stamps.
const unsigned int FPS_FRAMES = 10;
const int TIME_STAMP_COUNT = 64;

void DrawDebugStats() {
    if (g_bShowBuildVersion) {
        DrawDebugTextF(180, 30, g_buildVersion);
    }
    if (g_bShowFPS) {
        double fps;
        unsigned int frames = FPS_FRAMES;
        if ((unsigned int)g_gameFrameCount < 2) {
            fps = 1.0f;
        } else {
            if ((unsigned int)g_gameFrameCount <= FPS_FRAMES) {
                frames = g_gameFrameCount - 1;
            }
            int last = g_inputLogTimeStampIndex - 1;
            if (last < 0) {
                last += TIME_STAMP_COUNT;
            }
            int first = last - frames;
            if (first < 0) {
                first += TIME_STAMP_COUNT;
            }
            fps = frames / (g_inputLogTimeStamps[last] - g_inputLogTimeStamps[first]);
        }
        DrawDebugTextF(200, 450, "Fps %5.1f", fps);
    }
    if (g_bShowTextureStats) {
        unsigned int count;
        unsigned int bytes;
        if (g_pBackgroundStream != NULL) {
            g_pBackgroundStream->GetTexturePalette();
            ListSourceTextures(false, &count, &bytes);
        }
        DrawDebugTextF(350, 450, "Tex used = %d : %5.1f Mb", count, (float)bytes / (1024.0f * 1024.0f));
    }
    if (g_bShow2D3DStreamStats) {
        AudioVoiceStats stats;
        GetAudioSystem().GetVoiceStats(&stats);
        DrawDebugTextF(100, 450, "2D = %d    3D = %d    Streams = %d", stats.m_count2D, stats.m_count3D,
                       stats.m_streams);
    }
    if (g_bShowMemoryStats) {
        DebugMemoryStats stats = {0};
        if (g_bShowFPS) {
            DrawDebugTextF(300, 450, "Mem %dMb", stats.normalBytes >> 20);
            return;
        }
        DrawDebugTextF(0, 100, "free:   %dKb / %d", stats.freeBytes >> 10, stats.freeBlocks);
        DrawDebugTextF(0, 120, "normal: %dMb / %d", stats.normalBytes >> 20, stats.normalBlocks);
        DrawDebugTextF(0, 140, "crt:    %dKb / %d", stats.crtBytes >> 10, stats.crtBlocks);
        DrawDebugTextF(0, 160, "max:    %dMb", stats.maxBytes >> 20);
        DrawDebugTextF(0, 180, "all:    %dMb", stats.allBytes >> 20);
    }
}

void PlayMenuSound(int sound) {
    switch (sound) {
    case MNS_MoveCursor:
    case MNS_MoveCursor2:
        QueuePlaySound2D(S2D_Generic_IFMoveCursor, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_Select:
    case MNS_Select2:
        QueuePlaySound2D(S2D_Generic_IFSelect, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_Back:
        QueuePlaySound2D(S2D_Generic_IFBack, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_ButtonClick:
        QueuePlayOrResume2D(&g_menuSelectSound, S2D_Generic_IFButtonClick, -1, -1, -1, -1.0f, -1);
        break;
    case MNS_MouseOver:
        QueuePlayOrResume2D(&g_menuHighlightSound, S2D_Generic_IFMouseOver, -1, -1, -1, -1.0f, -1);
        break;
    case MNS_Continue:
        QueuePlaySound2D(S2D_Generic_IFContinue, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_CoinClick:
        QueuePlaySound2D(S2D_Generic_IFCoinClick, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_CoinMouseOver:
        QueuePlayOrResume2D(&g_menuHighlightSound, S2D_Generic_IFCoinMouseOver, -1, -1, -1, -1.0f, -1);
        break;
    case MNS_ParchPopUp:
        QueuePlaySound2D(S2D_Generic_IFParchPopUp, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_BoxPopUp:
        QueuePlaySound2D(S2D_Generic_IFBoxPopUp, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_CheckBoxClick:
        QueuePlaySound2D(S2D_Generic_IFCheckBoxClick, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_CoinClickMany:
        QueuePlaySound2D(S2D_Generic_IFCoinClickMany, -1, -1, -1, NULL, -1.0f, -1);
        break;
    case MNS_Error:
        QueuePlayOrResume2D(&g_menuRefusedSound, S2D_Generic_IFError, -1, -1, -1, -1.0f, -1);
        break;
    }
}
