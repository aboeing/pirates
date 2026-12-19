// The Miles calls the game makes (linux/miles/include/mss.h): a pool of voices, each pulling float frames from a
// decoder, resampled and mixed into one stereo SDL3 audio stream. Movies' sound joins the mix as voices fed from
// outside (miles_pcm.h), so this stream is the program's only one. Positioned voices go through one of three outputs:
// a constant-power stereo pan, or (a headphone mode) our own HRTF (hrtf.h) summed into the same stereo stream, or (a
// platform that has one) a spatial back end (spatial_backend.h) that renders each from its direction and owns the device.
#include <mss.h>
#include <miles_ext.h>

#include <math.h>
#include <string.h>

#include <mutex>
#include <vector>

#include <SDL3/SDL.h>

#include "capture.h"
#include "decoder.h"
#include "hrtf.h"
#include "miles_internal.h"
#include "miles_pcm.h"
#include "spatial_backend.h"

namespace {

const int MAX_SAMPLES = 256;
const int DEFAULT_SAMPLES = 64;  // Miles' default DIG_MIXER_CHANNELS; the game sizes its voice lists by it
const int DECODE_FRAMES = 512;
const int PREFERENCE_COUNT = 64;
const float PI = 3.14159265f;
const float SPEED_OF_SOUND = 343.0f;  // metres per second
// What a spatial back end is given for a voice's direction: below the horizon the ears hear little, and a listener
// raised over the scene (the overhead battle camera) would otherwise put every sound far below.
const float MIN_ELEVATION = -30.0f;
const float MAX_ELEVATION = 60.0f;
// The last of the rooms MilesSetHeadphoneRoom takes (Apple's kReverbRoomType_LargeHall2).
const int MAX_ROOM = 12;

struct Vec3 {
    float x, y, z;
};

Vec3 Sub(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

float Dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 Cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// -> the length; v is left alone when it is too short to have a direction.
float Normalise(Vec3* v) {
    float length = sqrtf(Dot(*v, *v));
    if (length > 1e-6f) {
        v->x /= length;
        v->y /= length;
        v->z /= length;
    }
    return length;
}

}  // namespace

struct _SAMPLE {
    U32 status = SMP_FREE;
    Decoder* decoder = NULL;
    float volume = 1.0f;
    float pan = 0.5f;
    S32 loopCount = 1;  // plays left, this one included; 0 is for ever
    S32 rate = 22050;
    AILSAMPLECB onEnd = NULL;
    // For the debug capture (capture.h): the sound's file name, and whether it ended since the last line listed it.
    char debugName[milescapture::NAME_CHARS] = "";
    bool endedSinceSnapshot = false;

    bool is3D = false;
    Vec3 position = {0, 0, 0};
    Vec3 velocity = {0, 0, 0};  // per millisecond
    Vec3 face = {0, 0, 1};
    Vec3 up = {0, 1, 0};
    float minDistance = 1.0f;
    float maxDistance = 200.0f;
    float coneInner = 360.0f;
    float coneOuter = 360.0f;
    float coneOuterVolume = 1.0f;
    // For a spatial back end: the z the game left out of the position, and a direction that overrides what the
    // height gives. The loudness never uses them.
    bool hasHeight = false;
    float height = 0.0f;
    bool hasElevation = false;
    float elevation = 0.0f;
    // The back end's bus this voice is on while it is mixed, -1 when none.
    int spatialBus = -1;
    // Which start of the sample this is (AIL_start_sample counts them): a back end with per-voice state takes a new one for
    // a new voice, though the handle and its bus are the same.
    uint32_t startId = 0;
    // For a spatial back end: the part of the voice that goes to the reverb (times the scene's amount), the gain the
    // last block ended on, and whether it is an ambience bed (a 2D voice).
    float reverbSend = 0.0f;
    float sendGain = 0.0f;
    bool ambience = false;

    // Decoded frames not yet played. bufferPos is the play head inside it (fractional: the resampler interpolates
    // between two frames); bufferBase is how many frames of the sound came before buffer[0], counting on through
    // loops.
    std::vector<float> buffer;
    int bufferFrames = 0;
    double bufferPos = 0.0;
    uint64_t bufferBase = 0;
    // The gains the last mixed block ended on; the next block ramps from them so a volume or position change does
    // not click.
    bool gainsSet = false;
    float gainLeft = 0.0f;
    float gainRight = 0.0f;
};

struct _STREAM {
    HSAMPLE sample;
    bool started;
    bool pausedWhilePlaying;
};

// A voice outside the pool (the game sizes and counts the pool's), fed through miles_pcm.h.
struct MilesPcmVoice {
    // Stereo frames at the driver's rate; the ones before readFrame have been mixed.
    std::vector<float> queue;
    size_t readFrame = 0;
    bool started = false;
    float gain = 1.0f;
    // What the last mixed block ended on, as for a sample's gains.
    bool gainSet = false;
    float mixedGain = 0.0f;
};

// The HRTF output's working set: the voice buses of one cycle (a spatial block with no ambience and no reverb, so the
// beds play as plain stereo) and the renderer's per-voice history. Allocated when the driver opens: the mixer thread
// allocates nothing.
struct HrtfOutput {
    // Frames mixed per cycle at most; a longer request is done in pieces.
    static const int FRAMES = 1024;
    hrtf::Renderer* renderer;
    milesspatial::Block block;
    std::vector<float> voiceBuffers;

    HrtfOutput() : renderer(hrtf::Create()), voiceBuffers((size_t)milesspatial::VOICE_BUSES * FRAMES, 0.0f) {
        memset(&block, 0, sizeof(block));
        for (int bus = 0; bus < milesspatial::VOICE_BUSES; bus++) {
            block.voice[bus] = voiceBuffers.data() + (size_t)bus * FRAMES;
        }
    }
    ~HrtfOutput() {
        hrtf::Destroy(renderer);
    }
};

struct _DIG_DRIVER {
    ~_DIG_DRIVER() {
        delete hrtfOutput;
    }
    int rate = 22050;
    SDL_AudioStream* output = NULL;
    uint64_t mixedFrames = 0;
    Vec3 listenerPosition = {0, 0, 0};
    Vec3 listenerFace = {0, 0, 1};
    Vec3 listenerUp = {0, 1, 0};
    float distanceFactor = 1.0f;
    float rolloffFactor = 1.0f;
    float dopplerFactor = 1.0f;
    // Not NULL when our HRTF renders the positioned voices into the SDL stereo stream.
    HrtfOutput* hrtfOutput = NULL;
    // Not NULL when a spatial back end does the output: then there is no SDL stream.
    milesspatial::Backend* spatial = NULL;
    HSAMPLE busOwner[milesspatial::VOICE_BUSES] = {};
    // The scene's reverb amount the last mixed block ended on (the amount ramps within a block).
    float reverbAmountMixed = 0.0f;
    // What MixVoiceSpatial renders before it is panned or sent to a bus: frames of mono or stereo.
    std::vector<float> scratch;
    char backend[320] = "SDL stereo";
};

namespace {

struct Miles {
    // Recursive, as Miles' own lock is: the game's end callbacks call back in (AIL_end_sample and others) from
    // the mixer.
    // Never held while calling into SDL's audio stream: the audio callback runs with the stream locked and then
    // takes this one.
    std::recursive_mutex mutex;
    _SAMPLE samples[MAX_SAMPLES];
    _DIG_DRIVER* driver = NULL;
    // The fed voices of the open driver.
    std::vector<MilesPcmVoice*> pcmVoices;
    SINTa preferences[PREFERENCE_COUNT] = {};
    AILMEMALLOCCB alloc = NULL;
    AILMEMFREECB free = NULL;
    bool manualMixing = false;
    uint32_t startCounter = 0;
    int headphoneMode = 0;
    // The scene's room and amount (MilesSetHeadphoneRoom): kept here, not in the driver, so the driver can be opened after.
    int headphoneRoom = -1;
    float headphoneAmount = 0.0f;
    // The open driver's spatial back end, for AIL_digital_latency: taken out under this lock before it is closed, so
    // a query never reaches a freed one. Never held while taking the mutex above.
    std::mutex spatialMutex;
    milesspatial::Backend* spatialBackend = NULL;
    char redistDirectory[512] = "";

    Miles() {
        ResetPreferences();
    }

    // Miles' defaults for the ones that mean something here.
    void ResetPreferences() {
        memset(preferences, 0, sizeof(preferences));
        preferences[DIG_MIXER_CHANNELS] = DEFAULT_SAMPLES;
        preferences[DIG_3D_MUTE_AT_MAX] = 1;
        preferences[DIG_DS_MIX_FRAGMENT_CNT] = 48;
    }
};

// Never destroyed: the game shuts Miles down from atexit, and the mixer thread may outlive static destructors.
Miles& State() {
    static Miles* miles = new Miles;
    return *miles;
}

typedef std::lock_guard<std::recursive_mutex> Lock;


int SampleLimit() {
    SINTa limit = State().preferences[DIG_MIXER_CHANNELS];
    return limit < 1 ? 1 : limit > MAX_SAMPLES ? MAX_SAMPLES : (int)limit;
}

bool IsLive(HSAMPLE s) {
    Miles& m = State();
    return s >= m.samples && s < m.samples + MAX_SAMPLES && s->status != SMP_FREE;
}

// Everything AIL_init_sample resets; the status becomes SMP_DONE.
void InitSample(HSAMPLE s) {
    delete s->decoder;
    *s = _SAMPLE();
    s->status = SMP_DONE;
}

// The capture's name of a voice: the file's own name, with nothing in it that would split a line.
void SetDebugName(HSAMPLE s, const char* name) {
    const char* base = name;
    for (const char* p = name; *p != 0; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    size_t n = 0;
    for (; base[n] != 0 && n < sizeof(s->debugName) - 1; n++) {
        unsigned char c = (unsigned char)base[n];
        s->debugName[n] = c <= ' ' || c == '|' || c == '{' || c == '}' ? '_' : (char)c;
    }
    s->debugName[n] = 0;
}

void SeekSample(HSAMPLE s, uint64_t frame) {
    if (s->decoder->totalFrames != 0 && frame > s->decoder->totalFrames) {
        frame = s->decoder->totalFrames;
    }
    s->decoder->Seek(frame);
    s->bufferFrames = 0;
    s->bufferPos = 0.0;
    s->bufferBase = frame;
}

uint64_t PlayedFrame(HSAMPLE s) {
    uint64_t frame = s->bufferBase + (uint64_t)s->bufferPos;
    uint64_t total = s->decoder->totalFrames;
    return total != 0 && frame > total ? frame % total : frame;
}

HSAMPLE AllocateSample() {
    Miles& m = State();
    int limit = SampleLimit();
    for (int i = 0; i < limit; i++) {
        if (m.samples[i].status == SMP_FREE) {
            InitSample(&m.samples[i]);
            return &m.samples[i];
        }
    }
    return NULL;
}

void ReleaseSample(HSAMPLE s) {
    InitSample(s);
    s->status = SMP_FREE;
}

// Drops the frames already played and decodes the next block after what is left, going round to the start of the
// sound when it loops. False when nothing more could be decoded: the sound has ended.
bool Refill(HSAMPLE s) {
    Decoder* decoder = s->decoder;
    int channels = decoder->channels;
    int played = (int)s->bufferPos;
    if (played > s->bufferFrames) {
        played = s->bufferFrames;
    }
    int kept = s->bufferFrames - played;
    s->buffer.resize((size_t)(kept + DECODE_FRAMES) * channels);
    if (played > 0 && kept > 0) {
        memmove(&s->buffer[0], &s->buffer[(size_t)played * channels], (size_t)kept * channels * sizeof(float));
    }
    s->bufferBase += played;
    s->bufferPos -= played;

    int decoded = 0;
    bool rewound = false;
    while (decoded < DECODE_FRAMES) {
        int got = (int)decoder->Read(&s->buffer[(size_t)(kept + decoded) * channels], DECODE_FRAMES - decoded);
        decoded += got;
        if (decoded == DECODE_FRAMES) {
            break;
        }
        // The end of the sound. A sound that gives nothing right after a rewind is empty: stop rather than spin.
        if (s->loopCount == 1 || (rewound && got == 0) || !decoder->Seek(0)) {
            break;
        }
        if (s->loopCount > 1) {
            s->loopCount--;
        }
        rewound = true;
    }
    s->bufferFrames = kept + decoded;
    return decoded > 0;
}

// The gains of a 2D voice, Miles' curves: volume is perceptual (a 10/6 power makes it linear), and the pan law is
// a 0.3 power that leaves a centred sound at 0.81 in both channels.
void Gains2D(HSAMPLE s, float* left, float* right) {
    float volume = powf(s->volume, 10.0f / 6.0f);
    if (s->pan == 0.5f) {
        *left = *right = volume * 0.812252196f;
    } else {
        *left = volume * powf(1.0f - s->pan, 0.3f);
        *right = volume * powf(s->pan, 0.3f);
    }
}

// What Miles' default falloff and the DirectSound cone make of a positioned voice: its volume (perceptual volume,
// full inside the minimum distance, inverse distance beyond it, silent past the maximum) and the way to it.
struct Attenuation {
    float volume;
    float rolloff;  // the distance's part of it alone: 1 inside the minimum distance, 0 past the maximum when muted
    float distance;
    Vec3 toSound;  // a unit vector, or as it was when the distance is too short to have a direction
};

Attenuation Attenuate3D(_DIG_DRIVER* dig, HSAMPLE s) {
    Attenuation a;
    a.toSound = Sub(s->position, dig->listenerPosition);
    a.distance = Normalise(&a.toSound);
    float distance = a.distance;
    Vec3 toSound = a.toSound;

    float volume = powf(s->volume, 10.0f / 6.0f);
    a.rolloff = 1.0f;
    if (distance > s->maxDistance && State().preferences[DIG_3D_MUTE_AT_MAX] != 0) {
        volume = 0.0f;
        a.rolloff = 0.0f;
    } else if (distance > s->minDistance) {
        float beyond = (distance < s->maxDistance ? distance : s->maxDistance) - s->minDistance;
        a.rolloff = s->minDistance / (s->minDistance + dig->rolloffFactor * beyond);
        volume *= a.rolloff;
    }

    if (s->coneInner < 360.0f && distance > 1e-6f) {
        Vec3 face = s->face;
        Normalise(&face);
        float cosine = -Dot(face, toSound);
        float angle = acosf(cosine < -1.0f ? -1.0f : cosine > 1.0f ? 1.0f : cosine) * (180.0f / PI);
        float inner = s->coneInner * 0.5f;
        float outer = s->coneOuter * 0.5f;
        if (angle >= outer) {
            volume *= s->coneOuterVolume;
        } else if (angle > inner) {
            float t = (angle - inner) / (outer - inner);
            volume *= 1.0f + t * (s->coneOuterVolume - 1.0f);
        }
    }
    a.volume = volume;
    return a;
}

// The pitch factor doppler gives a sound moving at its velocity (the game never gives the listener one): positive
// approach is towards the listener.
float DopplerPitch(_DIG_DRIVER* dig, HSAMPLE s, Vec3 toSound) {
    float approach = -Dot(s->velocity, toSound) * 1000.0f * dig->distanceFactor * dig->dopplerFactor;
    float limit = SPEED_OF_SOUND * 0.5f;
    approach = approach < -limit ? -limit : approach > limit ? limit : approach;
    return SPEED_OF_SOUND / (SPEED_OF_SOUND - approach);
}

// Miles' axes are left-handed: with y up and z ahead, up x face points right.
Vec3 ListenerRight(_DIG_DRIVER* dig) {
    Vec3 rightAxis = Cross(dig->listenerUp, dig->listenerFace);
    Normalise(&rightAxis);
    return rightAxis;
}

// The direction a spatial back end renders a positioned voice from, in the listener's frame: azimuth 0 ahead and
// positive to the right, elevation positive above. The game's listener is x right, y ahead, z up, and it passes -up
// as the orientation's up (the matrix' convention), so the axes come from the same cross product Gains3D pans by.
// The source's height is the one given (its position's z is the 0 the game sends), the listener's is its own, so a
// raised listener hears a sound at sea level below it. An elevation that was set overrides the height's.
void SpatialDirection(_DIG_DRIVER* dig, HSAMPLE s, float* azimuth, float* elevation) {
    Vec3 right = ListenerRight(dig);
    Vec3 ahead = dig->listenerFace;
    Normalise(&ahead);
    Vec3 up = Cross(right, ahead);
    Normalise(&up);
    Vec3 d = Sub({s->position.x, s->position.y, s->hasHeight ? s->height : s->position.z}, dig->listenerPosition);
    float length = Normalise(&d);
    float sideways = Dot(d, right);
    float forwards = Dot(d, ahead);
    // Straight above or below (less than a centimetre of horizontal offset) has no azimuth: ahead.
    float across = length * sqrtf(sideways * sideways + forwards * forwards);
    *azimuth = across > 0.01f ? atan2f(sideways, forwards) * (180.0f / PI) : 0.0f;
    float degrees = 0.0f;
    if (s->hasElevation) {
        degrees = s->elevation;
    } else if (length > 1e-6f) {
        float sine = Dot(d, up);
        degrees = asinf(sine < -1.0f ? -1.0f : sine > 1.0f ? 1.0f : sine) * (180.0f / PI);
    }
    *elevation = degrees < MIN_ELEVATION ? MIN_ELEVATION : degrees > MAX_ELEVATION ? MAX_ELEVATION : degrees;
}

// The next frames of the voice at its pitch, before gain, into scratch: one value a frame for a mono sound, two for
// a stereo one. Returns how many it made: fewer than frames when the sound reached its end.
int RenderVoice(_DIG_DRIVER* dig, HSAMPLE s, float pitch, float* scratch, int frames) {
    double step = s->rate > 0 ? (double)s->rate * pitch / dig->rate : 0.0;
    bool stereo = s->decoder->channels == 2;
    for (int i = 0; i < frames; i++) {
        int index = (int)s->bufferPos;
        // Interpolating needs the frame after the play head too.
        while (index + 1 >= s->bufferFrames) {
            if (!Refill(s)) {
                return i;
            }
            index = (int)s->bufferPos;
        }
        float t = (float)(s->bufferPos - index);
        if (stereo) {
            const float* f = &s->buffer[(size_t)index * 2];
            scratch[i * 2] = f[0] + (f[2] - f[0]) * t;
            scratch[i * 2 + 1] = f[1] + (f[3] - f[1]) * t;
        } else {
            const float* f = &s->buffer[index];
            scratch[i] = f[0] + (f[1] - f[0]) * t;
        }
        s->bufferPos += step;
    }
    return frames;
}

// The two functions below (Gains3D and MixVoice) are the mixer as it was before the spatial back end, verbatim, and
// they are what runs whenever no spatial back end is active (SDL stereo, tests, all of Linux). They are kept apart from
// the split Attenuate3D / RenderVoice versions the spatial path uses because the Linux build is compiled with
// -ffast-math: restructuring this arithmetic changes its rounding there (diffs of ~1e-8), and the normal stereo
// output must stay bit-identical to what it always was.
// The gains and pitch factor of a positioned voice: Miles' default falloff (full volume inside the minimum
// distance, inverse distance beyond it, silent past the maximum), the DirectSound cone, constant-power panning by
// how far to the listener's right the sound is, and doppler shift from the sound's velocity (the game never gives
// the listener one).
void Gains3D(_DIG_DRIVER* dig, HSAMPLE s, float* left, float* right, float* pitch) {
    Vec3 toSound = Sub(s->position, dig->listenerPosition);
    float distance = Normalise(&toSound);

    float volume = powf(s->volume, 10.0f / 6.0f);
    if (distance > s->maxDistance && State().preferences[DIG_3D_MUTE_AT_MAX] != 0) {
        volume = 0.0f;
    } else if (distance > s->minDistance) {
        float beyond = (distance < s->maxDistance ? distance : s->maxDistance) - s->minDistance;
        volume *= s->minDistance / (s->minDistance + dig->rolloffFactor * beyond);
    }

    if (s->coneInner < 360.0f && distance > 1e-6f) {
        Vec3 face = s->face;
        Normalise(&face);
        float cosine = -Dot(face, toSound);
        float angle = acosf(cosine < -1.0f ? -1.0f : cosine > 1.0f ? 1.0f : cosine) * (180.0f / PI);
        float inner = s->coneInner * 0.5f;
        float outer = s->coneOuter * 0.5f;
        if (angle >= outer) {
            volume *= s->coneOuterVolume;
        } else if (angle > inner) {
            float t = (angle - inner) / (outer - inner);
            volume *= 1.0f + t * (s->coneOuterVolume - 1.0f);
        }
    }

    // Miles' axes are left-handed: with y up and z ahead, up x face points right.
    Vec3 rightAxis = Cross(dig->listenerUp, dig->listenerFace);
    Normalise(&rightAxis);
    float side = distance > 1e-6f ? Dot(toSound, rightAxis) : 0.0f;
    float angle = (0.5f + 0.5f * side) * (PI * 0.5f);
    *left = volume * cosf(angle);
    *right = volume * sinf(angle);

    // Positive when the sound moves towards the listener.
    float approach = -Dot(s->velocity, toSound) * 1000.0f * dig->distanceFactor * dig->dopplerFactor;
    float limit = SPEED_OF_SOUND * 0.5f;
    approach = approach < -limit ? -limit : approach > limit ? limit : approach;
    *pitch = SPEED_OF_SOUND / (SPEED_OF_SOUND - approach);
}

// Adds the voice's next frames to out. True when the sound reached its end in this block.
bool MixVoice(_DIG_DRIVER* dig, HSAMPLE s, float* out, int frames) {
    float left, right;
    float pitch = 1.0f;
    if (s->is3D) {
        Gains3D(dig, s, &left, &right, &pitch);
    } else {
        Gains2D(s, &left, &right);
    }
    if (!s->gainsSet) {
        s->gainLeft = left;
        s->gainRight = right;
        s->gainsSet = true;
    }
    float gainLeft = s->gainLeft;
    float gainRight = s->gainRight;
    float leftStep = (left - gainLeft) / frames;
    float rightStep = (right - gainRight) / frames;
    s->gainLeft = left;
    s->gainRight = right;

    double step = s->rate > 0 ? (double)s->rate * pitch / dig->rate : 0.0;
    bool stereo = s->decoder->channels == 2;
    for (int i = 0; i < frames; i++) {
        int index = (int)s->bufferPos;
        // Interpolating needs the frame after the play head too.
        while (index + 1 >= s->bufferFrames) {
            if (!Refill(s)) {
                return true;
            }
            index = (int)s->bufferPos;
        }
        float t = (float)(s->bufferPos - index);
        if (stereo) {
            const float* f = &s->buffer[(size_t)index * 2];
            out[i * 2] += (f[0] + (f[2] - f[0]) * t) * gainLeft;
            out[i * 2 + 1] += (f[1] + (f[3] - f[1]) * t) * gainRight;
        } else {
            const float* f = &s->buffer[index];
            float value = f[0] + (f[1] - f[0]) * t;
            out[i * 2] += value * gainLeft;
            out[i * 2 + 1] += value * gainRight;
        }
        gainLeft += leftStep;
        gainRight += rightStep;
        s->bufferPos += step;
    }
    return false;
}

// Frees the bus of a voice that is no longer mixed through it.
void ReleaseSpatialBus(_DIG_DRIVER* dig, int bus) {
    if (dig->busOwner[bus] != NULL && dig->busOwner[bus]->spatialBus == bus) {
        dig->busOwner[bus]->spatialBus = -1;
    }
    dig->busOwner[bus] = NULL;
}

// The bus the voice is on, a free one when it has none, -1 when all are taken (it is panned then).
int SpatialBusOf(_DIG_DRIVER* dig, HSAMPLE s) {
    if (s->spatialBus >= 0 && dig->busOwner[s->spatialBus] == s) {
        return s->spatialBus;
    }
    for (int bus = 0; bus < milesspatial::VOICE_BUSES; bus++) {
        if (dig->busOwner[bus] == NULL) {
            dig->busOwner[bus] = s;
            s->spatialBus = bus;
            return bus;
        }
    }
    return -1;
}

// The mixer when an Apple spatial back end is active: adds the voice's next frames to out (or, for a positioned voice
// with a bus, to the bus; or, for an ambience bed, to the block's ambience). With reverbOn a voice that sends adds its
// send to the block's reverb (before the scene's amount: Mix applies that). True when the sound reached its end in this
// block.
bool MixVoiceSpatial(_DIG_DRIVER* dig, HSAMPLE s, float* out, int frames, milesspatial::Block* spatial,
              bool* busUsed, bool reverbOn) {
    int bus = spatial != NULL && s->is3D ? SpatialBusOf(dig, s) : -1;
    float left, right;
    float pitch = 1.0f;
    // What a positioned voice sends: its volume times the square root of the distance's rolloff (half the dry signal's
    // falloff in dB, so a far voice is relatively wetter without becoming all reverb; no cone, no pan), and nothing
    // where the distance mutes it.
    float sendTarget = 0.0f;
    if (bus >= 0) {
        // One gain, ramped as the pan's are; the pan is the back end's work. Unity: Apple's binaural mixer leaves white
        // noise straight ahead at 0.64 of its level in each ear (0.707 in the pan law) and the near ear louder to
        // the side (docs/features/headphone_audio.md has the measured levels).
        Attenuation a = Attenuate3D(dig, s);
        pitch = DopplerPitch(dig, s, a.toSound);
        left = right = a.volume;
        if (reverbOn && s->reverbSend > 0.0f && a.rolloff > 0.0f) {
            sendTarget = powf(s->volume, 10.0f / 6.0f) * sqrtf(a.rolloff) * s->reverbSend;
        }
    } else if (s->is3D) {
        Gains3D(dig, s, &left, &right, &pitch);  // an overflow voice (no free bus) is panned
    } else {
        Gains2D(s, &left, &right);
    }
    if (!s->gainsSet) {
        s->gainLeft = left;
        s->gainRight = right;
        s->sendGain = sendTarget;
        s->gainsSet = true;
    }
    float gainLeft = s->gainLeft;
    float gainRight = s->gainRight;
    float leftStep = (left - gainLeft) / frames;
    float rightStep = (right - gainRight) / frames;
    s->gainLeft = left;
    s->gainRight = right;
    float sendGain = reverbOn ? s->sendGain : 0.0f;
    float sendStep = (sendTarget - sendGain) / frames;
    s->sendGain = sendTarget;

    bool stereo = s->decoder->channels == 2;
    dig->scratch.resize((size_t)frames * 2);
    float* rendered = dig->scratch.data();
    int made = RenderVoice(dig, s, pitch, rendered, frames);
    if (bus >= 0) {
        float* to = spatial->voice[bus];
        float* send = reverbOn && (sendGain != 0.0f || sendTarget != 0.0f) ? spatial->reverb : NULL;
        for (int i = 0; i < made; i++) {
            float value = stereo ? (rendered[i * 2] + rendered[i * 2 + 1]) * 0.5f : rendered[i];
            to[i] = value * gainLeft;
            gainLeft += leftStep;
            if (send != NULL) {
                send[i] += value * sendGain;
                sendGain += sendStep;
            }
        }
        if (send != NULL) {
            spatial->reverbActive = true;
        }
        SpatialDirection(dig, s, &spatial->azimuth[bus], &spatial->elevation[bus]);
        spatial->start[bus] = s->startId;
        spatial->active[bus] = true;
        busUsed[bus] = true;
    } else {
        // A bed goes to the back end's bed bus when it has one; everything else (and a bed it cannot take) to the
        // stereo bypass, from which a 2D voice that sends also feeds the reverb the mono of what it plays.
        bool bed = spatial != NULL && s->ambience && !s->is3D && spatial->ambience != NULL;
        float* to = bed ? spatial->ambience : out;
        float* send = reverbOn && !s->is3D && s->reverbSend > 0.0f ? spatial->reverb : NULL;
        float sendScale = s->reverbSend * 0.5f;
        for (int i = 0; i < made; i++) {
            float l, r;
            if (stereo) {
                l = rendered[i * 2] * gainLeft;
                r = rendered[i * 2 + 1] * gainRight;
            } else {
                l = rendered[i] * gainLeft;
                r = rendered[i] * gainRight;
            }
            to[i * 2] += l;
            to[i * 2 + 1] += r;
            if (send != NULL) {
                send[i] += (l + r) * sendScale;
            }
            gainLeft += leftStep;
            gainRight += rightStep;
        }
        if (bed) {
            spatial->ambienceActive = true;
        }
        if (send != NULL) {
            spatial->reverbActive = true;
        }
    }
    return made < frames;
}

// Adds what the voice has queued, as far as it goes: an empty queue is a pause in the sound, not its end.
void MixPcmVoice(MilesPcmVoice* voice, float* out, int frames) {
    if (!voice->started) {
        return;
    }
    if (!voice->gainSet) {
        voice->mixedGain = voice->gain;
        voice->gainSet = true;
    }
    float gain = voice->mixedGain;
    float gainStep = (voice->gain - gain) / frames;
    voice->mixedGain = voice->gain;

    size_t queued = voice->queue.size() / 2 - voice->readFrame;
    int count = queued < (size_t)frames ? (int)queued : frames;
    const float* from = &voice->queue[voice->readFrame * 2];
    for (int i = 0; i < count; i++) {
        out[i * 2] += from[i * 2] * gain;
        out[i * 2 + 1] += from[i * 2 + 1] * gain;
        gain += gainStep;
    }
    voice->readFrame += count;
}

// One block of the open driver into out (interleaved stereo). With a spatial block, positioned voices go to its
// buses and out (its stereo) gets the rest, unclamped: the back end clamps what it finally outputs.
void Mix(_DIG_DRIVER* dig, float* out, int frames, milesspatial::Block* spatial = NULL) {
    if (frames <= 0) {
        return;
    }
    memset(out, 0, (size_t)frames * 2 * sizeof(float));
    Miles& m = State();
    Lock lock(m.mutex);
    if (m.driver != dig) {
        return;  // being closed
    }
    HSAMPLE ended[MAX_SAMPLES];
    int endedCount = 0;
    bool busUsed[milesspatial::VOICE_BUSES] = {};
    // The reverb is fed only while the scene has an amount (or had one in the last block: it ramps down).
    float amountBefore = dig->reverbAmountMixed;
    float amountNow = m.headphoneAmount;
    bool reverbOn = spatial != NULL && spatial->reverb != NULL && (amountBefore > 0.0f || amountNow > 0.0f);
    for (int i = 0; i < MAX_SAMPLES; i++) {
        HSAMPLE s = &m.samples[i];
        if (s->status != SMP_PLAYING || s->decoder == NULL) {
            continue;
        }
        bool reachedEnd = spatial != NULL ? MixVoiceSpatial(dig, s, out, frames, spatial, busUsed, reverbOn)
                                          : MixVoice(dig, s, out, frames);
        if (reachedEnd) {
            s->status = SMP_DONE;
            s->endedSinceSnapshot = true;
            ended[endedCount++] = s;
        }
    }
    if (spatial != NULL) {
        spatial->room = m.headphoneRoom;
        spatial->reverbAmount = amountNow;
        dig->reverbAmountMixed = amountNow;
        if (reverbOn && spatial->reverbActive) {
            // The sum of the sends, at the scene's amount: ramped across the block as the voices' gains are.
            for (int i = 0; i < frames; i++) {
                spatial->reverb[i] *= amountBefore + (amountNow - amountBefore) * (float)(i + 1) / (float)frames;
            }
        }
        // A bus whose voice was not mixed this block (paused, ended, released) is free for the next voice.
        for (int bus = 0; bus < milesspatial::VOICE_BUSES; bus++) {
            if (!busUsed[bus]) {
                ReleaseSpatialBus(dig, bus);
            }
        }
    }
    for (MilesPcmVoice* voice : m.pcmVoices) {
        MixPcmVoice(voice, out, frames);
    }
    if (spatial == NULL) {
        for (int i = 0; i < frames * 2; i++) {
            out[i] = out[i] < -1.0f ? -1.0f : out[i] > 1.0f ? 1.0f : out[i];
        }
    }
    dig->mixedFrames += frames;
    // After the mixing, as a callback may start, end or re-use any voice. Under the lock, as in Miles.
    for (int i = 0; i < endedCount; i++) {
        if (ended[i]->status == SMP_DONE && ended[i]->onEnd != NULL) {
            ended[i]->onEnd(ended[i]);
        }
    }
}

// The voices of a capture line (capture.h): the playing and paused ones, and those that ended since the last line.
// Under the Miles lock, taken here (the mixer thread takes it for every mix).
int SnapshotVoices(milescapture::Voice* out, int max, int* total) {
    Miles& m = State();
    Lock lock(m.mutex);
    int listed = 0;
    int count = 0;
    for (int i = 0; i < MAX_SAMPLES; i++) {
        HSAMPLE s = &m.samples[i];
        if (s->decoder == NULL) {
            continue;
        }
        int state;
        if (s->status == SMP_PLAYING) {
            state = milescapture::VOICE_PLAYING;
        } else if (s->status == SMP_STOPPED) {
            state = milescapture::VOICE_PAUSED;
        } else if (s->status == SMP_DONE && s->endedSinceSnapshot) {
            state = milescapture::VOICE_DONE;
        } else {
            continue;
        }
        s->endedSinceSnapshot = false;
        count++;
        if (listed < max) {
            milescapture::Voice& v = out[listed++];
            memcpy(v.name, s->debugName, sizeof(v.name));
            v.pos = PlayedFrame(s);
            v.volume = s->volume;
            v.pan = s->pan;
            v.state = state;
        }
    }
    for (MilesPcmVoice* voice : m.pcmVoices) {
        if (!voice->started) {
            continue;
        }
        count++;
        if (listed < max) {
            milescapture::Voice& v = out[listed++];
            snprintf(v.name, sizeof(v.name), "pcm-voice");
            v.pos = voice->readFrame;
            v.volume = voice->gain;
            v.pan = 0.5f;
            v.state = milescapture::VOICE_PLAYING;
        }
    }
    *total = count;
    return listed;
}

// The spatial back end's cycle: the same mix, into its block. (Capture: only the stereo the back end is given; the
// voices it renders from their directions are not in it.)
void SpatialRender(void* user, milesspatial::Block* block) {
    Mix((_DIG_DRIVER*)user, block->stereo, block->frames, block);
    milescapture::Push(block->stereo, block->frames);
}

// The last thing before the device, after SDL has converted the mix to the device's rate: saturates to full scale
// the way Miles' mixer saturates its 16-bit output. Converting 22.05 kHz to the device's rate rings around a mix
// that was already clamped, and without this the over-range samples (1.07 and more in a busy battle) go to the
// hardware as they are.
void SDLCALL SaturateOutput(void* userdata, const SDL_AudioSpec* spec, float* buffer, int bytes) {
    for (int i = 0; i < bytes / (int)sizeof(float); i++) {
        buffer[i] = buffer[i] < -1.0f ? -1.0f : buffer[i] > 1.0f ? 1.0f : buffer[i];
    }
}

// The mix with our HRTF: the positioned voices go to the voice buses with their directions (the original's Gains3D
// pan is not used for them), are convolved and summed into the stereo the rest of the mix is in, and the result is
// clamped as the stereo output's is.
void MixHrtf(_DIG_DRIVER* dig, float* out, int frames) {
    HrtfOutput* h = dig->hrtfOutput;
    for (int done = 0; done < frames; done += HrtfOutput::FRAMES) {
        int n = frames - done < HrtfOutput::FRAMES ? frames - done : HrtfOutput::FRAMES;
        float* stereo = out + done * 2;
        milesspatial::Block& block = h->block;
        block.frames = n;
        block.stereo = stereo;
        block.ambience = NULL;
        block.ambienceActive = false;
        block.reverb = NULL;
        block.reverbActive = false;
        block.room = -1;
        block.reverbAmount = 0.0f;
        memset(block.active, 0, sizeof(block.active));
        Mix(dig, stereo, n, &block);
        hrtf::Render(h->renderer, &block, stereo);
        for (int bus = 0; bus < milesspatial::VOICE_BUSES; bus++) {
            if (block.active[bus]) {
                // The next voice on this bus writes only what it renders.
                memset(block.voice[bus], 0, sizeof(float) * (size_t)n);
            }
        }
        for (int i = 0; i < n * 2; i++) {
            stereo[i] = stereo[i] < -1.0f ? -1.0f : stereo[i] > 1.0f ? 1.0f : stereo[i];
        }
    }
}

void SDLCALL AudioCallback(void* userdata, SDL_AudioStream* stream, int additionalBytes, int totalBytes) {
    float block[1024 * 2];
    _DIG_DRIVER* dig = (_DIG_DRIVER*)userdata;
    int frames = additionalBytes / (int)(2 * sizeof(float));
    while (frames > 0) {
        int count = frames < 1024 ? frames : 1024;
        if (dig->hrtfOutput != NULL) {
            MixHrtf(dig, block, count);
        } else {
            Mix(dig, block, count);
        }
        milescapture::Push(block, count);
        SDL_PutAudioStreamData(stream, block, count * (int)(2 * sizeof(float)));
        frames -= count;
    }
}

// SDL's dummy and disk drivers are how a run is kept silent (headless runs, the tests): no spatial output then,
// whatever the mode.
bool IsMutedAudioDriver() {
    const char* hint = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
    return hint != NULL && (SDL_strcasecmp(hint, "dummy") == 0 || SDL_strcasecmp(hint, "disk") == 0);
}

void SetBackendName(_DIG_DRIVER* dig, const char* name, const char* detail) {
    strncpy(dig->backend, name, sizeof(dig->backend) - 1);
    dig->backend[sizeof(dig->backend) - 1] = 0;
    if (detail != NULL && detail[0] != 0) {
        strncat(dig->backend, " (", sizeof(dig->backend) - strlen(dig->backend) - 1);
        strncat(dig->backend, detail, sizeof(dig->backend) - strlen(dig->backend) - 1);
        strncat(dig->backend, ")", sizeof(dig->backend) - strlen(dig->backend) - 1);
    }
}

// The stereo output: SDL's audio stream on the default device. Whatever the game asks for, the mix is stereo float;
// SDL converts to what the device takes.
#ifdef PIRATES_MILES_APPLE_SPATIAL
// Takes the back end away from AIL_digital_latency, then closes it (outside the Miles lock: it waits for a cycle).
void CloseSpatial(_DIG_DRIVER* dig) {
    Miles& m = State();
    milesspatial::Backend* backend = dig->spatial;
    {
        std::lock_guard<std::mutex> guard(m.spatialMutex);
        m.spatialBackend = NULL;
    }
    dig->spatial = NULL;
    if (backend != NULL) {
        milesspatial::Close(backend);
    }
}
#endif

bool OpenSdlOutput(_DIG_DRIVER* dig, const char* why, const char* name = "SDL stereo") {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return false;
    }
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, dig->rate};
    dig->output = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, AudioCallback, dig);
    if (dig->output == NULL) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    const char* driver = SDL_GetCurrentAudioDriver();
    char detail[160] = "";
    if (dig->hrtfOutput != NULL) {
        strncpy(detail, "SADIE II D1, SDL ", sizeof(detail) - 1);
    }
    strncat(detail, driver != NULL ? driver : "no driver", sizeof(detail) - strlen(detail) - 1);
    if (why != NULL) {
        strncat(detail, ", ", sizeof(detail) - strlen(detail) - 1);
        strncat(detail, why, sizeof(detail) - strlen(detail) - 1);
    }
    SetBackendName(dig, name, detail);
    return true;
}

S32 ToMilliseconds(uint64_t frames, int rate) {
    return rate > 0 ? (S32)(frames * 1000 / (uint64_t)rate) : 0;
}

}  // namespace

void MilesSetManualMixing(bool manual) {
    State().manualMixing = manual;
}

void MilesMixForTest(float* stereoFrames, int frames) {
    _DIG_DRIVER* dig = State().driver;
    if (dig != NULL) {
        Mix(dig, stereoFrames, frames);
    }
}

void MilesMixSpatialForTest(milesspatial::Block* block) {
    _DIG_DRIVER* dig = State().driver;
    if (dig != NULL) {
        Mix(dig, block->stereo, block->frames, block);
    }
}

uint64_t MilesMixedFrames() {
    Lock lock(State().mutex);
    return State().driver != NULL ? State().driver->mixedFrames : 0;
}

void MilesMixHrtfForTest(float* stereoFrames, int frames) {
    _DIG_DRIVER* dig = State().driver;
    if (dig != NULL) {
        if (dig->hrtfOutput == NULL) {
            dig->hrtfOutput = new HrtfOutput;
        }
        MixHrtf(dig, stereoFrames, frames);
    }
}

void MilesSetHeadphoneMode(int mode) {
    State().headphoneMode = mode < 0 ? 0 : mode > 2 ? 2 : mode;
}

bool MilesHeadphoneAudioAvailable() {
    // Our HRTF is software: it is there wherever the mixer is.
    return true;
}

bool MilesAppleSpatialAvailable() {
#ifdef PIRATES_MILES_APPLE_SPATIAL
    // Asked on every draw of the Options page: the components do not come and go.
    static const bool available = milesspatial::Available();
    return available;
#else
    return false;
#endif
}

const char* MilesActiveAudioBackend() {
    Miles& m = State();
    Lock lock(m.mutex);
    static char name[sizeof(m.driver->backend)];
    if (m.driver == NULL) {
        return "none";
    }
    memcpy(name, m.driver->backend, sizeof(name));
    return name;
}

void MilesSetSample3DHeight(HSAMPLE sample, float z) {
    Lock lock(State().mutex);
    if (IsLive(sample)) {
        sample->hasHeight = true;
        sample->height = z;
    }
}

void MilesSetSample3DElevation(HSAMPLE sample, float degrees) {
    Lock lock(State().mutex);
    if (IsLive(sample)) {
        sample->hasElevation = true;
        sample->elevation = degrees;
    }
}

void MilesSetHeadphoneRoom(int room, float amount) {
    Miles& m = State();
    Lock lock(m.mutex);
    m.headphoneRoom = room < 0 || room > MAX_ROOM ? -1 : room;
    m.headphoneAmount = amount > 0.0f ? (amount < 1.0f ? amount : 1.0f) : 0.0f;
}

void MilesSetSampleReverb(HSAMPLE sample, float send) {
    Lock lock(State().mutex);
    if (IsLive(sample)) {
        sample->reverbSend = send > 0.0f ? (send < 1.0f ? send : 1.0f) : 0.0f;
    }
}

void MilesSetSampleAmbience(HSAMPLE sample, int on) {
    Lock lock(State().mutex);
    if (IsLive(sample)) {
        sample->ambience = on != 0;
    }
}

void MilesDebugSetSampleName(HSAMPLE sample, const char* name) {
    Lock lock(State().mutex);
    if (IsLive(sample) && name != NULL) {
        SetDebugName(sample, name);
    }
}

void MilesDebugSetCaptureClock(int (*clock)(void)) {
    milescapture::SetClock(clock);
}

bool MilesDebugStartCapture(const char* directory) {
    Miles& m = State();
    int rate;
    {
        Lock lock(m.mutex);
        if (m.driver == NULL) {
            return false;
        }
        rate = m.driver->rate;
    }
    return milescapture::Start(directory, rate, SnapshotVoices);
}

MilesPcmVoice* MilesPcmOpen(void* digitalDriver, int* rate) {
    Miles& m = State();
    Lock lock(m.mutex);
    if (digitalDriver == NULL || m.driver != digitalDriver) {
        return NULL;
    }
    MilesPcmVoice* voice = new MilesPcmVoice;
    m.pcmVoices.push_back(voice);
    *rate = m.driver->rate;
    return voice;
}

void MilesPcmClose(MilesPcmVoice* voice) {
    if (voice == NULL) {
        return;
    }
    Miles& m = State();
    {
        Lock lock(m.mutex);
        for (size_t i = 0; i < m.pcmVoices.size(); i++) {
            if (m.pcmVoices[i] == voice) {
                m.pcmVoices.erase(m.pcmVoices.begin() + i);
                break;
            }
        }
    }
    delete voice;
}

void MilesPcmStart(MilesPcmVoice* voice) {
    Lock lock(State().mutex);
    if (voice != NULL) {
        voice->started = true;
    }
}

void MilesPcmWrite(MilesPcmVoice* voice, const float* stereoFrames, int frames, int maxQueuedFrames) {
    if (voice == NULL || frames <= 0) {
        return;
    }
    Lock lock(State().mutex);
    std::vector<float>& queue = voice->queue;
    queue.insert(queue.end(), stereoFrames, stereoFrames + (size_t)frames * 2);
    // The mixed frames go, and with them whatever is over the limit.
    size_t queued = queue.size() / 2 - voice->readFrame;
    size_t limit = maxQueuedFrames > 0 ? (size_t)maxQueuedFrames : 0;
    size_t dropped = voice->readFrame + (queued > limit ? queued - limit : 0);
    queue.erase(queue.begin(), queue.begin() + dropped * 2);
    voice->readFrame = 0;
}

int MilesPcmQueuedFrames(MilesPcmVoice* voice) {
    Lock lock(State().mutex);
    return voice != NULL ? (int)(voice->queue.size() / 2 - voice->readFrame) : 0;
}

void MilesPcmSetGain(MilesPcmVoice* voice, float gain) {
    Lock lock(State().mutex);
    if (voice != NULL) {
        voice->gain = gain < 0.0f ? 0.0f : gain;
    }
}

S32 AILCALL AIL_startup(void) {
    Lock lock(State().mutex);
    State().ResetPreferences();
    return 1;
}

void AILCALL AIL_shutdown(void) {
    AIL_close_digital_driver(State().driver);
}

SINTa AILCALL AIL_set_preference(U32 number, SINTa value) {
    Lock lock(State().mutex);
    if (number >= PREFERENCE_COUNT) {
        return -1;
    }
    SINTa old = State().preferences[number];
    State().preferences[number] = value;
    return old;
}

// Nothing is loaded from it: the decoders are built in.
char* AILCALL AIL_set_redist_directory(char const* dir) {
    Miles& m = State();
    Lock lock(m.mutex);
    // (Not snprintf: under the compatibility headers that is the game's own in linux/winshim, which the test
    // programs do not link.)
    strncpy(m.redistDirectory, dir != NULL ? dir : "", sizeof(m.redistDirectory) - 1);
    m.redistDirectory[sizeof(m.redistDirectory) - 1] = 0;
    return m.redistDirectory;
}

// The allocator is kept but not used: the game's one reaches through its audio driver object, which is gone by
// the time the atexit shutdown runs.
AILMEMALLOCCB AILCALL AIL_mem_use_malloc(AILMEMALLOCCB fn) {
    Lock lock(State().mutex);
    AILMEMALLOCCB old = State().alloc;
    State().alloc = fn;
    return old;
}

AILMEMFREECB AILCALL AIL_mem_use_free(AILMEMFREECB fn) {
    Lock lock(State().mutex);
    AILMEMFREECB old = State().free;
    State().free = fn;
    return old;
}

HDIGDRIVER AILCALL AIL_open_digital_driver(U32 frequency, S32 bits, S32 channel, U32 flags) {
    Miles& m = State();
    if (m.driver != NULL || frequency == 0) {
        return NULL;
    }
    _DIG_DRIVER* dig = new _DIG_DRIVER;
    dig->rate = (int)frequency;
    const char* why = NULL;
    // Mode 2, and mode 1 where there is no Apple back end (or it fails), is our HRTF on the SDL stereo output.
    bool wantHrtf = false;
    if (m.headphoneMode != 0 && !m.manualMixing) {
        if (IsMutedAudioDriver()) {
            why = "the SDL audio driver is muted";
        } else {
#ifdef PIRATES_MILES_APPLE_SPATIAL
            if (m.headphoneMode == 1) {
                char description[288] = "";
                dig->spatial = milesspatial::Open((int)frequency, SpatialRender, dig, description, sizeof(description));
                if (dig->spatial != NULL) {
                    // The mixer thread must not grow this.
                    dig->scratch.reserve((size_t)4096 * 2);
                    {
                        std::lock_guard<std::mutex> guard(m.spatialMutex);
                        m.spatialBackend = dig->spatial;
                    }
                    SetBackendName(dig, "Apple Spatial Audio", description);
                } else {
                    why = "Apple Spatial Audio would not open";
                    wantHrtf = true;
                }
            } else {
                wantHrtf = true;
            }
#else
            wantHrtf = true;
#endif
        }
    }
    if (dig->spatial == NULL) {
        if (m.manualMixing) {
            SetBackendName(dig, "none", "manual mixing");
        } else {
            if (wantHrtf) {
                dig->hrtfOutput = new HrtfOutput;
                dig->scratch.reserve((size_t)4096 * 2);
            }
            if (!OpenSdlOutput(dig, why, wantHrtf ? "Software HRTF" : "SDL stereo")) {
                delete dig;
                return NULL;
            }
        }
    }
    {
        Lock lock(m.mutex);
        m.driver = dig;
    }
#ifdef PIRATES_MILES_APPLE_SPATIAL
    if (dig->spatial != NULL && !milesspatial::Start(dig->spatial)) {
        // Nothing has been rendered yet, so the stereo output (with our HRTF) can take over.
        CloseSpatial(dig);
        dig->hrtfOutput = new HrtfOutput;
        dig->scratch.reserve((size_t)4096 * 2);
        if (!OpenSdlOutput(dig, "Apple Spatial Audio would not start", "Software HRTF")) {
            Lock lock(m.mutex);
            m.driver = NULL;
            delete dig;
            return NULL;
        }
    }
#endif
    if (dig->output != NULL) {
        SDL_SetAudioPostmixCallback(SDL_GetAudioStreamDevice(dig->output), SaturateOutput, NULL);
        SDL_ResumeAudioStreamDevice(dig->output);
    }
    return dig;
}

void AILCALL AIL_close_digital_driver(HDIGDRIVER dig) {
    Miles& m = State();
    {
        Lock lock(m.mutex);
        if (dig == NULL || m.driver != dig) {
            return;
        }
        m.driver = NULL;
        // Their owners still hold them and close them; they are only no longer mixed.
        m.pcmVoices.clear();
        for (int i = 0; i < MAX_SAMPLES; i++) {
            if (m.samples[i].status != SMP_FREE) {
                ReleaseSample(&m.samples[i]);
            }
        }
    }
    // Outside the lock: destroying the stream waits for a running callback, which may be waiting for the lock.
    // After SDL_Quit (the game's atexit shutdown) SDL has destroyed the stream itself.
#ifdef PIRATES_MILES_APPLE_SPATIAL
    CloseSpatial(dig);
#endif
    if (dig->output != NULL && SDL_WasInit(SDL_INIT_AUDIO) != 0) {
        SDL_DestroyAudioStream(dig->output);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    // No callback pushes any more: flush the capture.
    milescapture::Stop();
    delete dig;
}

// How long before mixed sound is heard, in ms: what waits in the stream plus two device buffers (the one being
// played and the one queued behind it), which is as much as SDL can tell.
S32 AILCALL AIL_digital_latency(HDIGDRIVER dig) {
    Miles& m = State();
    SDL_AudioStream* output = NULL;
#ifdef PIRATES_MILES_APPLE_SPATIAL
    bool spatial = false;
#endif
    int rate = 0;
    {
        Lock lock(m.mutex);
        if (dig == NULL || m.driver != dig) {
            return 0;
        }
        output = dig->output;
        rate = dig->rate;
#ifdef PIRATES_MILES_APPLE_SPATIAL
        spatial = dig->spatial != NULL;
#endif
    }
#ifdef PIRATES_MILES_APPLE_SPATIAL
    if (spatial) {
        std::lock_guard<std::mutex> guard(m.spatialMutex);
        return m.spatialBackend != NULL ? milesspatial::LatencyMs(m.spatialBackend) : 0;
    }
#endif
    if (output == NULL) {
        return 0;
    }
    double seconds = 0.0;
    int queuedBytes = SDL_GetAudioStreamQueued(output);
    if (queuedBytes > 0) {
        seconds += (double)queuedBytes / (2 * sizeof(float)) / rate;
    }
    SDL_AudioSpec deviceSpec;
    int deviceFrames = 0;
    if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(output), &deviceSpec, &deviceFrames) &&
        deviceSpec.freq > 0) {
        seconds += 2.0 * deviceFrames / deviceSpec.freq;
    }
    return (S32)(seconds * 1000.0 + 0.5);
}

// The mix is always plain stereo.
void AILCALL AIL_set_speaker_configuration(HDIGDRIVER dig, MSSVECTOR3D* array, S32 n_channels, F32 falloff_power) {
}

HSAMPLE AILCALL AIL_allocate_sample_handle(HDIGDRIVER dig) {
    Lock lock(State().mutex);
    if (dig == NULL || State().driver != dig) {
        return NULL;
    }
    return AllocateSample();
}

void AILCALL AIL_release_sample_handle(HSAMPLE S) {
    Lock lock(State().mutex);
    if (IsLive(S)) {
        ReleaseSample(S);
    }
}

// The format does not matter: a sample plays in the format of the file it is given.
S32 AILCALL AIL_init_sample(HSAMPLE S, S32 format) {
    Lock lock(State().mutex);
    if (!IsLive(S)) {
        return 0;
    }
    InitSample(S);
    return 1;
}

S32 AILCALL AIL_set_named_sample_file(HSAMPLE S, C8 const* file_type_suffix, void const* file_image, U32 file_size,
                                      S32 block) {
    Lock lock(State().mutex);
    if (!IsLive(S)) {
        return 0;
    }
    InitSample(S);
    // The decoder is picked by what the image is, not by the suffix.
    S->decoder = OpenMemoryDecoder(file_image, file_size);
    if (S->decoder == NULL) {
        return 0;
    }
    S->rate = S->decoder->rate;
    return 1;
}

S32 AILCALL AIL_set_sample_file(HSAMPLE S, void const* file_image, S32 block) {
    return AIL_set_named_sample_file(S, ".wav", file_image, 0, block);
}

void AILCALL AIL_start_sample(HSAMPLE S) {
    Lock lock(State().mutex);
    if (!IsLive(S) || S->decoder == NULL) {
        return;
    }
    SeekSample(S, 0);
    S->gainsSet = false;
    S->startId = ++State().startCounter;
    S->status = SMP_PLAYING;
}

void AILCALL AIL_stop_sample(HSAMPLE S) {
    Lock lock(State().mutex);
    if (IsLive(S) && S->status == SMP_PLAYING) {
        S->status = SMP_STOPPED;
    }
}

// Miles also restarts a finished sample from where it stopped, which is its end: it would end again at once and
// call the end callback a second time. A finished sample is left alone here.
void AILCALL AIL_resume_sample(HSAMPLE S) {
    Lock lock(State().mutex);
    if (IsLive(S) && S->status == SMP_STOPPED) {
        S->gainsSet = false;
        S->status = SMP_PLAYING;
    }
}

void AILCALL AIL_end_sample(HSAMPLE S) {
    Lock lock(State().mutex);
    if (!IsLive(S) || S->status == SMP_DONE) {
        return;
    }
    S->status = SMP_DONE;
    S->endedSinceSnapshot = true;
    if (S->onEnd != NULL) {
        S->onEnd(S);
    }
}

U32 AILCALL AIL_sample_status(HSAMPLE S) {
    Lock lock(State().mutex);
    return IsLive(S) ? S->status : SMP_FREE;
}

void AILCALL AIL_set_sample_volume_pan(HSAMPLE S, F32 volume, F32 pan) {
    Lock lock(State().mutex);
    if (IsLive(S)) {
        S->volume = volume < 0.0f ? 0.0f : volume;
        S->pan = pan < 0.0f ? 0.0f : pan > 1.0f ? 1.0f : pan;
    }
}

void AILCALL AIL_sample_volume_pan(HSAMPLE S, F32* volume, F32* pan) {
    Lock lock(State().mutex);
    if (!IsLive(S)) {
        return;
    }
    if (volume != NULL) {
        *volume = S->volume;
    }
    if (pan != NULL) {
        *pan = S->pan;
    }
}

void AILCALL AIL_set_sample_playback_rate(HSAMPLE S, S32 playback_rate) {
    Lock lock(State().mutex);
    if (IsLive(S) && playback_rate > 0) {
        S->rate = playback_rate;
    }
}

S32 AILCALL AIL_sample_playback_rate(HSAMPLE S) {
    Lock lock(State().mutex);
    return IsLive(S) ? S->rate : 0;
}

void AILCALL AIL_set_sample_loop_count(HSAMPLE S, S32 loop_count) {
    Lock lock(State().mutex);
    if (IsLive(S)) {
        S->loopCount = loop_count;
    }
}

S32 AILCALL AIL_sample_loop_count(HSAMPLE S) {
    Lock lock(State().mutex);
    return IsLive(S) ? S->loopCount : -1;
}

void AILCALL AIL_set_sample_position(HSAMPLE S, U32 pos) {
    Lock lock(State().mutex);
    if (IsLive(S) && S->decoder != NULL) {
        SeekSample(S, S->decoder->ByteToFrame(pos));
    }
}

U32 AILCALL AIL_sample_position(HSAMPLE S) {
    Lock lock(State().mutex);
    return IsLive(S) && S->decoder != NULL ? S->decoder->FrameToByte(PlayedFrame(S)) : 0;
}

// As in Miles, the times are at the sample's current playback rate.
void AILCALL AIL_sample_ms_position(HSAMPLE S, S32* total_milliseconds, S32* current_milliseconds) {
    Lock lock(State().mutex);
    if (!IsLive(S) || S->decoder == NULL) {
        return;
    }
    if (total_milliseconds != NULL) {
        *total_milliseconds = ToMilliseconds(S->decoder->totalFrames, S->rate);
    }
    if (current_milliseconds != NULL) {
        *current_milliseconds = ToMilliseconds(PlayedFrame(S), S->rate);
    }
}

AILSAMPLECB AILCALL AIL_register_EOS_callback(HSAMPLE S, AILSAMPLECB EOS) {
    Lock lock(State().mutex);
    if (!IsLive(S)) {
        return NULL;
    }
    AILSAMPLECB old = S->onEnd;
    S->onEnd = EOS;
    return old;
}

S32 AILCALL AIL_WAV_info(void const* WAV_image, AILSOUNDINFO* info) {
    WavInfo wav;
    if (info == NULL || !ReadWavInfo(WAV_image, &wav)) {
        return 0;
    }
    info->format = wav.format;
    info->data_ptr = wav.data;
    info->data_len = wav.dataBytes;
    info->rate = wav.rate;
    info->bits = wav.bits;
    info->channels = wav.channels;
    info->channel_mask = wav.channelMask;
    info->samples = wav.frames;
    info->block_size = wav.blockBytes;
    info->initial_ptr = wav.data;
    return 1;
}

// A stream is a sample of the driver's pool whose decoder reads the file as it plays, so the mixer does the
// streaming and there is nothing to service. Taking a pool sample matters: the game counts how many streams open
// while the pool is full to split the pool between its voice kinds.
HSTREAM AILCALL AIL_open_stream(HDIGDRIVER dig, char const* filename, S32 stream_mem) {
    Lock lock(State().mutex);
    if (dig == NULL || State().driver != dig || filename == NULL) {
        return NULL;
    }
    HSAMPLE sample = AllocateSample();
    if (sample == NULL) {
        return NULL;
    }
    sample->decoder = OpenFileDecoder(filename);
    if (sample->decoder == NULL) {
        ReleaseSample(sample);
        return NULL;
    }
    sample->rate = sample->decoder->rate;
    SetDebugName(sample, filename);
    _STREAM* stream = new _STREAM;
    stream->sample = sample;
    stream->started = false;
    stream->pausedWhilePlaying = false;
    return stream;
}

void AILCALL AIL_close_stream(HSTREAM stream) {
    Lock lock(State().mutex);
    if (stream == NULL) {
        return;
    }
    // The driver may have been closed first, which released every sample.
    if (IsLive(stream->sample)) {
        ReleaseSample(stream->sample);
    }
    delete stream;
}

HSAMPLE AILCALL AIL_stream_sample_handle(HSTREAM stream) {
    return stream != NULL ? stream->sample : NULL;
}

S32 AILCALL AIL_service_stream(HSTREAM stream, S32 fillup) {
    return stream != NULL ? 0 : -1;
}

void AILCALL AIL_start_stream(HSTREAM stream) {
    Lock lock(State().mutex);
    if (stream == NULL) {
        return;
    }
    AIL_start_sample(stream->sample);
    stream->started = true;
    stream->pausedWhilePlaying = false;
}

// Unpausing a stream that was never started starts it, as in Miles.
void AILCALL AIL_pause_stream(HSTREAM stream, S32 onoff) {
    Lock lock(State().mutex);
    if (stream == NULL) {
        return;
    }
    if (onoff) {
        if (AIL_sample_status(stream->sample) == SMP_PLAYING) {
            AIL_stop_sample(stream->sample);
            stream->pausedWhilePlaying = true;
        }
    } else if (!stream->started) {
        AIL_start_stream(stream);
    } else if (stream->pausedWhilePlaying) {
        AIL_resume_sample(stream->sample);
        stream->pausedWhilePlaying = false;
    }
}

// SMP_STOPPED until it is started, not the SMP_DONE of its fresh sample: the game polls for SMP_DONE to tell that
// a stream has played out.
S32 AILCALL AIL_stream_status(HSTREAM stream) {
    Lock lock(State().mutex);
    if (stream == NULL) {
        return -1;
    }
    return stream->started ? (S32)AIL_sample_status(stream->sample) : SMP_STOPPED;
}

void AILCALL AIL_set_stream_loop_count(HSTREAM stream, S32 count) {
    if (stream != NULL) {
        AIL_set_sample_loop_count(stream->sample, count);
    }
}

S32 AILCALL AIL_stream_loop_count(HSTREAM stream) {
    return stream != NULL ? AIL_sample_loop_count(stream->sample) : -1;
}

// A stream's times are at the file's own rate, whatever its sample's playback rate is (Miles does the same).
void AILCALL AIL_set_stream_ms_position(HSTREAM S, S32 milliseconds) {
    Lock lock(State().mutex);
    if (S == NULL || !IsLive(S->sample) || milliseconds < 0) {
        return;
    }
    SeekSample(S->sample, (uint64_t)milliseconds * S->sample->decoder->rate / 1000);
}

void AILCALL AIL_stream_ms_position(HSTREAM S, S32* total_milliseconds, S32* current_milliseconds) {
    Lock lock(State().mutex);
    if (S == NULL || !IsLive(S->sample)) {
        return;
    }
    Decoder* decoder = S->sample->decoder;
    if (total_milliseconds != NULL) {
        // Never 0: the game takes a position modulo this.
        S32 total = ToMilliseconds(decoder->totalFrames, decoder->rate);
        *total_milliseconds = total > 0 ? total : 1;
    }
    if (current_milliseconds != NULL) {
        *current_milliseconds = ToMilliseconds(PlayedFrame(S->sample), decoder->rate);
    }
}

void AILCALL AIL_set_3D_distance_factor(HDIGDRIVER dig, F32 factor) {
    Lock lock(State().mutex);
    if (dig != NULL && State().driver == dig) {
        dig->distanceFactor = factor;
    }
}

void AILCALL AIL_set_3D_rolloff_factor(HDIGDRIVER dig, F32 factor) {
    Lock lock(State().mutex);
    if (dig != NULL && State().driver == dig) {
        dig->rolloffFactor = factor;
    }
}

void AILCALL AIL_set_3D_doppler_factor(HDIGDRIVER dig, F32 factor) {
    Lock lock(State().mutex);
    if (dig != NULL && State().driver == dig) {
        dig->dopplerFactor = factor;
    }
}

void AILCALL AIL_set_listener_3D_position(HDIGDRIVER dig, F32 X, F32 Y, F32 Z) {
    Lock lock(State().mutex);
    if (dig != NULL && State().driver == dig) {
        dig->listenerPosition = {X, Y, Z};
    }
}

void AILCALL AIL_set_listener_3D_orientation(HDIGDRIVER dig, F32 X_face, F32 Y_face, F32 Z_face, F32 X_up, F32 Y_up,
                                             F32 Z_up) {
    Lock lock(State().mutex);
    if (dig != NULL && State().driver == dig) {
        dig->listenerFace = {X_face, Y_face, Z_face};
        dig->listenerUp = {X_up, Y_up, Z_up};
    }
}

void AILCALL AIL_set_sample_3D_position(HSAMPLE obj, F32 X, F32 Y, F32 Z) {
    Lock lock(State().mutex);
    if (IsLive(obj)) {
        obj->is3D = true;
        obj->position = {X, Y, Z};
    }
}

void AILCALL AIL_set_sample_3D_velocity_vector(HSAMPLE obj, F32 dX_per_ms, F32 dY_per_ms, F32 dZ_per_ms) {
    Lock lock(State().mutex);
    if (IsLive(obj)) {
        obj->velocity = {dX_per_ms, dY_per_ms, dZ_per_ms};
    }
}

void AILCALL AIL_set_sample_3D_orientation(HSAMPLE obj, F32 X_face, F32 Y_face, F32 Z_face, F32 X_up, F32 Y_up,
                                           F32 Z_up) {
    Lock lock(State().mutex);
    if (IsLive(obj)) {
        obj->face = {X_face, Y_face, Z_face};
        obj->up = {X_up, Y_up, Z_up};
    }
}

void AILCALL AIL_set_sample_3D_distances(HSAMPLE S, F32 max_dist, F32 min_dist, S32 auto_3D_wet_atten) {
    Lock lock(State().mutex);
    if (IsLive(S)) {
        S->maxDistance = max_dist;
        S->minDistance = min_dist > 1e-6f ? min_dist : 1e-6f;
    }
}

void AILCALL AIL_set_sample_3D_cone(HSAMPLE S, F32 inner_angle, F32 outer_angle, F32 outer_volume_level) {
    Lock lock(State().mutex);
    if (IsLive(S)) {
        S->coneInner = inner_angle;
        S->coneOuter = outer_angle > inner_angle ? outer_angle : inner_angle;
        S->coneOuterVolume = outer_volume_level;
    }
}
