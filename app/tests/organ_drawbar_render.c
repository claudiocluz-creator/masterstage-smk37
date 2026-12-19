/* Standalone host harness: render single isolated drawbars (dry, no Leslie/drive/cab/tape/AO-28)
 * from eng_organ.c, for direct A/B comparison against real Hammond/clonewheel reference captures.
 * Not part of the firmware build or run_tests.sh; a manual dev tool for tonewheel harmonic work.
 *   gcc -O2 -I app/dsp -o organ_drawbar_render app/tests/organ_drawbar_render.c app/dsp/eng_organ.c -lm
 *   ./organ_drawbar_render OUT_DIR   (writes c3_1..c3_4.wav, c4_1..c4_4.wav: drawbars 1-4 at two notes) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../dsp/eng_organ.h"

static void write_wav(const char *path, const int32_t *lr, int frames, int fs)
{
    FILE *f = fopen(path, "wb");
    uint32_t data_bytes = (uint32_t)frames * 2u * 2u; /* stereo, 16-bit */
    uint32_t riff_sz = 36u + data_bytes;
    uint16_t ch = 2, bits = 16;
    uint32_t sr = (uint32_t)fs, byte_rate = sr * ch * (bits / 8);
    uint16_t block_align = ch * (bits / 8);
    int i;
    fwrite("RIFF", 1, 4, f); fwrite(&riff_sz, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    { uint32_t fmt_sz = 16; uint16_t fmt_tag = 1; fwrite(&fmt_sz, 4, 1, f); fwrite(&fmt_tag, 2, 1, f); }
    fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&byte_rate, 4, 1, f);
    fwrite(&block_align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    for (i = 0; i < frames * 2; i++) {
        int32_t v = lr[i] >> 8; /* 24-bit -> 16-bit */
        int16_t s = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
        fwrite(&s, 2, 1, f);
    }
    fclose(f);
}

static void render_one(int midi_note, int drawbar_idx, const char *out_path)
{
    organ_state_t o;
    static int32_t outL[2 * 44100 * 2], outR[2 * 44100 * 2], lr[2 * 44100 * 2];
    int total = 44100 * 2, i, done = 0;

    organ_init(&o);
    for (i = 0; i < ORG_NDRAWBARS; i++)
        organ_set_drawbar(&o, i, 0);
    organ_set_drawbar(&o, drawbar_idx, 8);
    o.p.perc_on   = 0;
    o.p.key_click = 0;
    o.p.drive     = 0;
    o.p.rotary_on = 0;   /* no Leslie */
    o.cab_tone    = 0;   /* no additive cabinet resonance */
    o.pre_glue    = 0;   /* no AO-28 warmth/H2 stage */
    o.tape_warm   = 100; /* tape fully open (bypass) */

    organ_note_on(&o, midi_note, 100);
    while (done < total) {
        int32_t blockL[32] = {0}, blockR[32] = {0};
        int n = 32;
        organ_render_block(&o, blockL, blockR, 32767);
        memcpy(outL + done, blockL, n * sizeof(int32_t));
        memcpy(outR + done, blockR, n * sizeof(int32_t));
        done += n;
    }
    for (i = 0; i < total; i++) { lr[2*i] = outL[i]; lr[2*i+1] = outR[i]; }
    write_wav(out_path, lr, total, 44100);
    printf("wrote %s (note=%d drawbar=%d)\n", out_path, midi_note, drawbar_idx);
}

int main(int argc, char **argv)
{
    const char *outdir = argc > 1 ? argv[1] : ".";
    char path[512];
    int note, d;
    struct { int note; const char *tag; } notes[2] = { {60, "c3"}, {72, "c4"} };
    for (note = 0; note < 2; note++) {
        for (d = 0; d < 4; d++) {
            snprintf(path, sizeof(path), "%s/%s_%d.wav", outdir, notes[note].tag, d + 1);
            render_one(notes[note].note, d, path);
        }
    }
    return 0;
}
