// What the game asks of the Miles replacement (linux/miles) beyond RAD's API (mss.h). The Windows builds link RAD's
// Miles 9.x, which has none of these: every call is under PIRATES_LINUX / PIRATES_MACOS.
#pragma once

#include <mss.h>

// Headphone audio, Config.ini's [Modern] HeadphoneAudio: 0 the plain stereo pan, 1 the best 3D back end the platform
// has (macOS: Apple Spatial Audio, our HRTF if that will not open; elsewhere our HRTF), 2 our own HRTF only (software,
// on the SDL stereo output: no head tracking, no reverb, no beds). Before AIL_open_digital_driver: the back end is
// chosen as the driver opens. A muted SDL audio driver (dummy, disk) keeps the plain stereo pan whatever the mode.
void MilesSetHeadphoneMode(int mode);
// Whether a 3D headphone back end exists here (our HRTF is software: always; the option row is offered when it is).
bool MilesHeadphoneAudioAvailable();
// Whether mode 1 means Apple Spatial Audio on this machine (macOS with its components); otherwise it means the HRTF.
bool MilesAppleSpatialAvailable();
// A line for the log: the back end the open driver mixes through, with its device where it has one.
const char* MilesActiveAudioBackend();

// The height of a 3D sample (the z the game's AIL_set_sample_3D_position leaves out: it passes (x, y, 0)). Only the
// direction a spatial back end renders it from uses it; the loudness is the position's.
void MilesSetSample3DHeight(HSAMPLE sample, float z);
// Renders a 3D sample from this elevation (degrees above the listener's horizon) whatever its height, for the sounds
// a script places level with the listener (gulls, creaks). Direction only, like the height.
void MilesSetSample3DElevation(HSAMPLE sample, float degrees);

// The scene's reverb for the headphone audio (a spatial back end only; the others ignore it). room is a room of Apple's
// AUReverbRoomType (the MilesRoom values below) or -1 for none, amount 0..1 how much of what a sound sends reaches the
// reverb. A sound's own send (MilesSetSampleReverb) times this is the level it sends at.
enum MilesRoom {
    MILES_ROOM_SmallRoom = 0,
    MILES_ROOM_MediumRoom = 1,
    MILES_ROOM_LargeRoom = 2,
    MILES_ROOM_MediumHall = 3,
    MILES_ROOM_LargeHall = 4,
    MILES_ROOM_MediumChamber = 6,
    MILES_ROOM_LargeRoom2 = 9,
};
void MilesSetHeadphoneRoom(int room, float amount);
// How much of this sample (3D, or 2D on the stereo bypass) goes to the reverb, before the scene's amount: 0 none.
// Reset when the sample is loaded again.
void MilesSetSampleReverb(HSAMPLE sample, float send);
// Marks a 2D sample (or a stream's) as an ambience bed: a spatial back end renders it as a bed that follows the head
// instead of the stereo bypass. Reset when the sample is loaded again.
void MilesSetSampleAmbience(HSAMPLE sample, int on);

// Debug capture of the mix (audio-capture.wav) and of its levels and voices every 50 ms (audio-levels.log), in the
// directory given (it ends in its separator), overwriting the last run's. Call after AIL_open_digital_driver; false
// when there is no driver or a file will not open. Stopped and flushed when the driver is closed. With Apple Spatial
// Audio only the stereo the back end is given is captured, not the voices it spatialises.
bool MilesDebugStartCapture(const char* directory);
// The clock of the lines' elapsed= (the game's GetElapsedTimeMs, as whole ms). Called on the mixer thread, so it must
// be safe there. Set before MilesDebugStartCapture.
void MilesDebugSetCaptureClock(int (*clock)(void));
// The name a voice has in audio-levels.log (the file's name; a path is cut to its last part). Streams are named when
// they open; a sample (loaded from memory) has none until this is called after it is loaded. Cleared with the sample.
void MilesDebugSetSampleName(HSAMPLE sample, const char* name);
