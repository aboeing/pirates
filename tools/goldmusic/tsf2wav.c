// tsf2wav.c - minimal TinySoundFont + TinyMidiLoader offline renderer (MIDI -> WAV)
// usage: ./tsf2wav <file.mid> <bank.sf2> <out.wav> [gain_dB]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TSF_IMPLEMENTATION
#include "../../third_party/tinysoundfont/tsf.h"
#define TML_IMPLEMENTATION
#include "../../third_party/tinysoundfont/tml.h"

#define SR 44100

static void put32(FILE* f, unsigned int v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); fputc((v >> 16) & 0xFF, f); fputc((v >> 24) & 0xFF, f); }
static void put16(FILE* f, unsigned int v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); }

int main(int argc, char** argv)
{
    if (argc < 4) { printf("usage: %s <file.mid> <bank.sf2> <out.wav> [gain_dB]\n", argv[0]); return 1; }

    tsf* sf = tsf_load_filename(argv[2]);
    if (!sf) { printf("error: cannot load soundfont %s\n", argv[2]); return 2; }
    tsf_set_output(sf, TSF_STEREO_INTERLEAVED, SR, (argc > 4) ? (float)atof(argv[4]) : 0.0f);

    tml_message* msg = tml_load_filename(argv[1]);
    if (!msg) { printf("error: cannot load midi %s\n", argv[1]); return 3; }

    // end of song = last event time + 3s tail
    double endTime = 0.0;
    for (tml_message* m = msg; m; m = m->next) if (m->time > endTime) endTime = m->time;
    endTime += 3000.0;

    FILE* out = fopen(argv[3], "wb");
    if (!out) { printf("error: cannot write %s\n", argv[3]); return 4; }
    for (int i = 0; i < 44; i++) fputc(0, out); // placeholder WAV header

    short buf[TSF_RENDER_EFFECTSAMPLEBLOCK * 2];
    double msec = 0.0;
    unsigned long long frames = 0;

    while (msec < endTime)
    {
        int block = TSF_RENDER_EFFECTSAMPLEBLOCK;
        msec += block * (1000.0 / SR);
        for (; msg && msec >= msg->time; msg = msg->next)
        {
            switch (msg->type)
            {
            case TML_PROGRAM_CHANGE:
                tsf_channel_set_presetnumber(sf, msg->channel, msg->program, (msg->channel == 9));
                break;
            case TML_NOTE_ON:
                tsf_channel_note_on(sf, msg->channel, msg->key, msg->velocity / 127.0f);
                break;
            case TML_NOTE_OFF:
                tsf_channel_note_off(sf, msg->channel, msg->key);
                break;
            case TML_PITCH_BEND:
                tsf_channel_set_pitchwheel(sf, msg->channel, msg->pitch_bend);
                break;
            case TML_CONTROL_CHANGE:
                tsf_channel_midi_control(sf, msg->channel, msg->control, msg->control_value);
                break;
            }
        }
        tsf_render_short(sf, buf, block, 0);
        fwrite(buf, sizeof(short) * 2, (size_t)block, out);
        frames += block;
    }
    fclose(out);

    // fix up the header now that we know the length
    out = fopen(argv[3], "r+b");
    unsigned int dataBytes = (unsigned int)(frames * 4);
    fseek(out, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, out); put32(out, 36 + dataBytes); fwrite("WAVEfmt ", 1, 8, out);
    put32(out, 16); put16(out, 1); put16(out, 2); put32(out, SR); put32(out, SR * 4); put16(out, 4); put16(out, 16);
    fwrite("data", 1, 4, out); put32(out, dataBytes);
    fclose(out);

    tml_free(msg);
    tsf_close(sf);
    printf("%s -> %s  (%.2f s, %llu frames)\n", argv[1], argv[3], (double)frames / SR, frames);
    return 0;
}
