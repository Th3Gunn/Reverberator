#ifndef FX_DSP_H
#define FX_DSP_H

#include <stdint.h>

// ============================================================================
// SYSTEM CONSTANTS
// ============================================================================
#define FX_SAMPLE_RATE  44100.0f
#define FX_BLOCK_SIZE   32          // 32 stereo frames per DMA half-buffer
#define TWO_PI       6.2831853f
#define FX_LN1000       6.9077553f  // -ln(0.001) for RT60 (-60 dB) calculation

// Reverb engine IDs
enum {
    FREEVERB = 0,
    DATTORRO = 1,
    FDN      = 2
};

// Dattorro sub-modes (ReverbFX.type)
enum {
    DATTORRO_PLATE = 0,
    DATTORRO_BLOOM = 1
};

// FDN matrix types (ReverbFX.type)
enum {
    FDN_HADAMARD    = 0,
    FDN_HOUSEHOLDER = 1
};

// ============================================================================
// UNIVERSAL DELAY LINE PRIMITIVE
// ============================================================================
typedef struct {
    float   *buf;
    uint32_t size;   // Fixed physical capacity (allocated once at boot)
    uint32_t idx;
} DelayLine;

// ============================================================================
// REVERB BLOCK (100% Wet Output — Mix handled in main.c via LM1972 + wet_gain)
// ============================================================================
#define REV_MAX_PREDELAY 44100  // 1.0 s at 44.1 kHz

typedef struct {
    uint8_t enabled;    // 0 = bypass, 1 = active
    uint8_t engine;     // FREEVERB, DATTORRO, FDN
    uint8_t type;       // 0..127 (sub-mode of chosen engine)
    uint8_t decay;      // 0..127
    uint8_t size;       // 0..127
    uint8_t predelay;   // 0..127
    uint8_t lp;         // 0..127
    uint8_t hp;         // 0..127
    uint8_t mix;        // 0..127 (mirrored from UI; crossfade handled in main.c)
    uint8_t param1;     // 0..127 (stereo spread / LFO rate / FDN matrix size)
    uint8_t param2;     // 0..127 (Bloom feedback / input diffusion & modulation)
    uint8_t param3;

    DelayLine predelayL;
    DelayLine predelayR;
    uint32_t  pred_sample;
    float     hp_alpha;
    float     lp_alpha;
    float     hpL, hpR;
    float     lpL, lpR;
    float    *tank_mem;
} ReverbFX;

void rev_init(ReverbFX *r, float *sdram_base);
void rev_update_params(ReverbFX *r);
void rev_process(ReverbFX *r, float *bufL, float *bufR, uint32_t frames);

#endif // FX_DSP_H
