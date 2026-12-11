#include "fx_dsp.h"
#include <math.h>
#include <string.h>

#define REV_POOL_LINES   24
#define REV_POOL_MAX_LEN 6800

static DelayLine pool[REV_POOL_LINES];

// ============================================================================
// DSP PRIMITIVES
// ============================================================================
static inline float delay_read(const DelayLine *d)
{
    return d->buf[d->idx];
}

static inline float delay_read_at(const DelayLine *d, uint32_t delay_sample)
{
    int32_t rp = (int32_t)d->idx - (int32_t)delay_sample;
    if (rp < 0) rp += (int32_t)d->size;
    return d->buf[rp];
}

static inline float delay_read_interp(const DelayLine *d, float delay_sample)
{
    float rp = (float)d->idx - delay_sample;
    while (rp < 0.0f) rp += (float)d->size;

    uint32_t i0 = (uint32_t)rp;
    float    fr = rp - (float)i0;
    if (i0 >= d->size) i0 %= d->size;
    uint32_t i1 = (i0 + 1 >= d->size) ? 0 : i0 + 1;

    return d->buf[i0] + fr * (d->buf[i1] - d->buf[i0]);
}

static inline void delay_write(DelayLine *d, float in)
{
    d->buf[d->idx] = in;
    if (++d->idx >= d->size) d->idx = 0;
}

static inline float allpass_at(DelayLine *d, uint32_t delay_sample, float in, float gain)
{
    float out = delay_read_at(d, delay_sample);
    float w   = in + gain * out;
    delay_write(d, w);
    return out - gain * w;
}

static inline float allpass_interp(DelayLine *d, float delay_sample, float in, float gain)
{
    float out = delay_read_interp(d, delay_sample);
    float w   = in + gain * out;
    delay_write(d, w);
    return out - gain * w;
}

static DelayLine alloc_delay_line(float **mem, uint32_t max_size)
{
    memset(*mem, 0, max_size * sizeof(float));
    DelayLine d = { .buf = *mem, .size = max_size, .idx = 0 };
    *mem += max_size;
    return d;
}

// ============================================================================
// PARAMETERS
// ============================================================================
#define FV_COMBS       8
#define FV_ALLPASS     4
#define FDN_MAX_N      16
#define FDN_MAX_SCALE  1.45f
#define FDN_MOD_MARGIN 16

static const uint16_t fv_comb_len[FV_COMBS]  = { 2003, 2137, 2297, 2441, 2557, 2683, 2801, 2909 };
static const uint16_t fv_allpass_len[FV_ALLPASS] = { 997, 797, 613, 409 };

static const uint16_t dat_in_allpass_len[4]    = { 211, 159, 563, 411 };
static const uint16_t dat_bloom_allpass_len[4] = { 1103, 1451, 1823, 2207 };

static const uint16_t fdn_base_len[FDN_MAX_N] = {
    1381, 1511, 1667, 1823, 1997, 2179, 2371, 2579,
    2797, 3023, 3259, 3511, 3769, 4049, 4339, 4643
};
static const uint16_t FDN_IN_ALLPASS_LEN[2][2] = {
    { 173, 443 }, // L
    { 191, 467 }  // R
};

static struct {
    uint8_t  active_engine;

    // Shared
    float    damp;
    float    cur_size;
    float    target_size;
    float    decay;
    float    in_diff;
    float    lfo_inc;
    float    mod_depth;

    // Freeverb
    uint32_t spread;

    // Dattorro
    uint8_t  bloom_on;
    float    bloom_fb;
    float    dat_diff2;

    // FDN
    uint8_t  fdn_N;
    uint8_t  fdn_matrix_type;
    float    fdn_out_norm;
    float    fdn_gain[FDN_MAX_N];
} param;

// ============================================================================
// 1. FREEVERB
// ============================================================================
static struct {
    float comb_lpL[FV_COMBS];
    float comb_lpR[FV_COMBS];
} s_fv;

static inline float fv_comb_at(DelayLine *d, float *lp, uint32_t len, float in, float room, float damp)
{
    float out = delay_read_at(d, len);
    *lp += (1.0f - damp) * (out - *lp);
    delay_write(d, in + (*lp) * room);
    return out;
}

static void freeverb(const float *inL, const float *inR, float *outL, float *outR, uint32_t frames)
{
    DelayLine *combL = &pool[0];
    DelayLine *combR = &pool[8];
    DelayLine *apL   = &pool[16];
    DelayLine *apR   = &pool[20];

    for (uint32_t n = 0; n < frames; n++)
    {
        float rev_in = (inL[n] + inR[n]) * 0.03f;
        float accL = 0.0f, accR = 0.0f;

        for (int c = 0; c < FV_COMBS; c++)
        {
            accL += fv_comb_at(&combL[c], &s_fv.comb_lpL[c], fv_comb_len[c], rev_in, param.decay, param.damp);
            accR += fv_comb_at(&combR[c], &s_fv.comb_lpR[c], fv_comb_len[c] + param.spread,  rev_in, param.decay, param.damp);
        }

        for (int a = 0; a < FV_ALLPASS; a++)
        {
            accL = allpass_at(&apL[a], fv_allpass_len[a], accL, 0.5f);
            accR = allpass_at(&apR[a], fv_allpass_len[a] + param.spread,  accR, 0.5f);
        }

        outL[n] = accL;
        outR[n] = accR;
    }
}

// ============================================================================
// 2. DATTORRO
// ============================================================================
#define DAT_MOD_EXCURSION 18.0f

static const float DAT_MOD_LEN[2]     = {  997.0f, 1347.0f };
static const float DAT_DLY1_LEN[2]    = { 6599.0f, 6249.0f };
static const float DAT_ALLPASS_LEN[2] = { 2669.0f, 3937.0f };
static const float DAT_DLY2_LEN[2]    = { 5513.0f, 4687.0f };

static const uint16_t DAT_RAW_TAP[2][7] = {
    { 394, 4401, 2831, 2954, 2945, 277, 1578 }, // L
    { 522, 5368, 1817, 3956, 3124, 496,  179 }  // R
};

static struct
{
    float lp[2];
    float tank[2];
    float lfo_phase;
    float bloom_state;
}dattorro_param;

static inline float dat_mod_allpass(DelayLine *d, float base_len, float lfo, float gain, float in)
{
    float out = delay_read_interp(d, base_len + lfo * DAT_MOD_EXCURSION);
    float w   = in - gain * out;
    delay_write(d, w);
    return out + gain * w;
}

static void dattorro(const float *inL, const float *inR, float *outL, float *outR, uint32_t frames)
{
    DelayLine *bloom_allpass = &pool[0];
    DelayLine *in_allpass    = &pool[4];
    DelayLine *mod_allpass   = &pool[8];
    DelayLine *dly1          = &pool[10];
    DelayLine *allpass2      = &pool[12];
    DelayLine *dly2          = &pool[14];

    const float diff1_b = param.in_diff * 0.8333f;

    for (uint32_t n = 0; n < frames; n++)
    {
        param.cur_size += 0.0005f * (param.target_size - param.cur_size); //soft size change to avoid clicks
        const float size = param.cur_size;

        float x = (inL[n] + inR[n]) * 0.5f;

        if (param.bloom_on)
        {
            float b = x + dattorro_param.bloom_state * param.bloom_fb;
            for (int i = 0; i < 4; i++)
            {
                b = allpass_at(&bloom_allpass[i], dat_bloom_allpass_len[i], b, 0.65f);
            }
            dattorro_param.bloom_state = b;
            x = b * 0.5f;
        }

        x = allpass_at(&in_allpass[0], dat_in_allpass_len[0], x, param.in_diff);
        x = allpass_at(&in_allpass[1], dat_in_allpass_len[1], x, param.in_diff);
        x = allpass_at(&in_allpass[2], dat_in_allpass_len[2], x, diff1_b);
        x = allpass_at(&in_allpass[3], dat_in_allpass_len[3], x, diff1_b);

        float lfo[2] = {
            sinf(dattorro_param.lfo_phase * TWO_PI),
            cosf(dattorro_param.lfo_phase * TWO_PI)
        };
        dattorro_param.lfo_phase += param.lfo_inc;
        if (dattorro_param.lfo_phase >= 1.0f) dattorro_param.lfo_phase -= 1.0f;

        // 0 = L, 1 = R
        float new_tank[2];
        for (int ch = 0; ch < 2; ch++)
        {
            int other = ch ^ 1;

            float acc = x + dattorro_param.tank[other];
            acc = dat_mod_allpass(&mod_allpass[ch], DAT_MOD_LEN[ch] * size, lfo[ch], 0.70f, acc);

            float d1 = delay_read_interp(&dly1[ch], DAT_DLY1_LEN[ch] * size);
            delay_write(&dly1[ch], acc);

            dattorro_param.lp[ch] += (1.0f - param.damp) * (d1 - dattorro_param.lp[ch]);
            acc = allpass_interp(&allpass2[ch], DAT_ALLPASS_LEN[ch] * size, dattorro_param.lp[ch] * param.decay, -param.dat_diff2);

            new_tank[ch] = delay_read_interp(&dly2[ch], DAT_DLY2_LEN[ch] * size) * param.decay;
            delay_write(&dly2[ch], acc);
        }
        dattorro_param.tank[0] = new_tank[0];
        dattorro_param.tank[1] = new_tank[1];

        float out[2];
        for (int ch = 0; ch < 2; ch++) //summing taps
        {
            int other = ch ^ 1;
            const uint16_t *tap = DAT_RAW_TAP[ch];

            float y =  delay_read_interp(&dly1[other],     (float)tap[0] * size)
                     + delay_read_interp(&dly1[other],     (float)tap[1] * size)
                     - delay_read_interp(&allpass2[other], (float)tap[2] * size)
                     + delay_read_interp(&dly2[other],     (float)tap[3] * size)
                     - delay_read_interp(&dly1[ch],        (float)tap[4] * size)
                     - delay_read_interp(&allpass2[ch],    (float)tap[5] * size)
                     - delay_read_interp(&dly2[ch],        (float)tap[6] * size);

            out[ch] = y * 0.6f;
        }

        outL[n] = out[0];
        outR[n] = out[1];
    }
}

// ============================================================================
// 3. FDN
// ============================================================================
static struct
{
    float lp[FDN_MAX_N];
    float lfo_phase;
} fdn_param;

static inline void hadamard(float *v, uint8_t N)
{
    for (uint8_t step = 1; step < N; step <<= 1)
    {
        for (uint8_t i = 0; i < N; i += (step << 1))
        {
            for (uint8_t j = 0; j < step; j++)
            {
                float a = v[i + j];
                float b = v[i + j + step];
                v[i + j]        = a + b;
                v[i + j + step] = a - b;
            }
        }
    }
    const float norm = (N == 16) ? 0.25f : ((N == 8) ? 0.35355339f : 0.5f); //matrix size dependent gain normalization to prevent clipping
    for (uint8_t i = 0; i < N; i++)
    {
    	v[i] *= norm;
    }
}

static inline void householder(float *v, uint8_t N)
{
    float sum = 0.0f;
    for (uint8_t i = 0; i < N; i++)
    {
    	sum += v[i];
    }
    const float scale = (2.0f / (float)N) * sum;
    for (uint8_t i = 0; i < N; i++)
    {
    	v[i] -= scale;
    }
}

static void fdn(const float *inL, const float *inR, float *outL, float *outR, uint32_t frames)
{
    DelayLine *in_allpass = &pool[0]; // [0..1] = L, [2..3] = R
    DelayLine *dly        = &pool[4];

    const float lfo_inc  = 0.65f / FX_SAMPLE_RATE;
    const float in_scale = 0.5f * param.fdn_out_norm;

    for (uint32_t n = 0; n < frames; n++)
    {
        param.cur_size += 0.0005f * (param.target_size - param.cur_size); // soft size change to prevent clicks
        const float size = param.cur_size;

        float x[2] = { inL[n], inR[n] };

        if (param.in_diff > 0.001f) // additional input diffusion
        {
            for (int ch = 0; ch < 2; ch++)
            {
                x[ch] = allpass_at(&in_allpass[ch * 2],     FDN_IN_ALLPASS_LEN[ch][0], x[ch], param.in_diff);
                x[ch] = allpass_at(&in_allpass[ch * 2 + 1], FDN_IN_ALLPASS_LEN[ch][1], x[ch], param.in_diff);
            }
        }

        float lfoSin = 0.0f, lfoCos = 0.0f;
        if (param.mod_depth > 0.05f) //additional modulation
        {
            lfoSin = sinf(fdn_param.lfo_phase * TWO_PI) * param.mod_depth;
            lfoCos = cosf(fdn_param.lfo_phase * TWO_PI) * param.mod_depth;
            fdn_param.lfo_phase += lfo_inc;
            if (fdn_param.lfo_phase >= 1.0f) fdn_param.lfo_phase -= 1.0f;
        }

        float v[FDN_MAX_N];
        for (uint8_t i = 0; i < param.fdn_N; i++)
        {
            float tap = (float)fdn_base_len[i] * size;
            if (i < 4 && param.mod_depth > 0.05f)
            {
                float mod = (i & 1) ? lfoCos : lfoSin;
                if (i & 2) mod = -mod;
                tap += mod;
            }
            float raw = delay_read_interp(&dly[i], tap);

            fdn_param.lp[i] += (1.0f - param.damp) * (raw - fdn_param.lp[i]);
            v[i] = fdn_param.lp[i] * param.fdn_gain[i];
        }

        if (param.fdn_matrix_type == FDN_HOUSEHOLDER)
        {
            householder(v, param.fdn_N);
        }
        else
        {
            hadamard(v, param.fdn_N);
        }

        for (uint8_t i = 0; i < param.fdn_N; i++)
        {
            float sign = (i & 2) ? -1.0f : 1.0f;
            float inj  = x[i & 1] * sign * in_scale;
            delay_write(&dly[i], v[i] + inj);
        }

        float y[2] = { 0.0f, 0.0f };
        for (uint8_t i = 0; i < param.fdn_N; i++)
        {
            float sign = (i & 2) ? -1.0f : 1.0f;
            y[i & 1] += v[i] * sign;
        }

        outL[n] = y[0] * param.fdn_out_norm;
        outR[n] = y[1] * param.fdn_out_norm;
    }
}

// ============================================================================
// 4. REVERB SUBFUNCTIONS
// ============================================================================
static void rev_predelay(ReverbFX *r, const float *inL, const float *inR, float *outL, float *outR, uint32_t frames)
{
    for (uint32_t n = 0; n < frames; n++)
    {
        outL[n] = delay_read_at(&r->predelayL, r->pred_sample);
        outR[n] = delay_read_at(&r->predelayR, r->pred_sample);
        delay_write(&r->predelayL, inL[n]);
        delay_write(&r->predelayR, inR[n]);
    }
}

static void rev_highpass(ReverbFX *r, float *bufL, float *bufR, uint32_t frames)
{
    for (uint32_t n = 0; n < frames; n++)
    {
        r->hpL = r->hp_alpha * r->hpL + (1.0f - r->hp_alpha) * bufL[n];
        r->hpR = r->hp_alpha * r->hpR + (1.0f - r->hp_alpha) * bufR[n];
        bufL[n] -= r->hpL;
        bufR[n] -= r->hpR;
    }
}

static void rev_tank(ReverbFX *r, const float *inL, const float *inR, float *outL, float *outR, uint32_t frames)
{
    switch (r->engine)
    {
        case DATTORRO:
        	dattorro(inL, inR, outL, outR, frames);
        	break;
        case FDN:
        	fdn(inL, inR, outL, outR, frames);
        	break;
        case FREEVERB:
        default:
        	freeverb(inL, inR, outL, outR, frames);
        	break;
    }
}

static void rev_lowpass(ReverbFX *r, float *bufL, float *bufR, uint32_t frames)
{
    for (uint32_t n = 0; n < frames; n++)
    {
        r->lpL += r->lp_alpha * (bufL[n] - r->lpL);
        r->lpR += r->lp_alpha * (bufR[n] - r->lpR);
        bufL[n] = r->lpL;
        bufR[n] = r->lpR;
    }
}

// ============================================================================
// 5. REVERB — PUBLIC API
// ============================================================================
void rev_update_params(ReverbFX *r)
{
    // 1. Common pre-delay & EQ
    float pred_ms  = (r->predelay / 127.0f) * 1000.0f;
    r->pred_sample = (uint32_t)(pred_ms * (FX_SAMPLE_RATE / 1000.0f));
    if (r->pred_sample >= REV_MAX_PREDELAY)
    {
        r->pred_sample = REV_MAX_PREDELAY - 1;
    }

    float hp_hz = 20.0f  + (r->hp / 127.0f) * 980.0f;
    float lp_hz = 500.0f + (r->lp / 127.0f) * 19500.0f;
    r->hp_alpha = expf(-TWO_PI * hp_hz / FX_SAMPLE_RATE);
    r->lp_alpha = 1.0f - expf(-TWO_PI * lp_hz / FX_SAMPLE_RATE);

    // 2. Common normalized controls (0.0f .. 1.0f)
    const float d    = r->decay  / 127.0f;
    const float size = r->size   / 127.0f;
    const float lp   = r->lp     / 127.0f;
    const float p1   = r->param1 / 127.0f;
    const float p2   = r->param2 / 127.0f;

    param.damp       = 0.82f - lp * 0.72f;
    param.decay = (r->engine == FREEVERB)   ? (0.70f + d * 0.285f)   : (0.35f + d * 0.64f);
    param.target_size  = (r->engine == FDN) ? (0.45f + size * 1.00f) : (0.55f + size * 0.45f);
    param.in_diff    = (r->engine == FDN)   ? (p2 * 0.52f)           : (0.35f + p2 * 0.40f);
    param.lfo_inc    = (0.10f + p1 * 2.90f) / FX_SAMPLE_RATE;
    param.mod_depth  = p2 * 10.0f;

    // Snap size and clear scalar filter states when switching engines
    if (r->engine != param.active_engine)
    {
        param.active_engine = r->engine;
        param.cur_size = param.target_size;
    }

    // 3. Engine-specific mappings (expf stays strictly inside FDN)
    if (r->engine == FREEVERB)
    {
        param.spread = 8 + (r->param1 * 32) / 127;
    }
    else if (r->engine == DATTORRO) {
    	param.bloom_on = (r->type == DATTORRO_BLOOM) ? 1 : 0;
    	param.bloom_fb = 0.40f + p2 * 0.38f;
    	param.dat_diff2    = param.decay + 0.15f;
        if (param.dat_diff2 < 0.25f)
        {
        	param.dat_diff2 = 0.25f;
        }
        if (param.dat_diff2 > 0.50f)
        {
        	param.dat_diff2 = 0.50f;
        }
    }
    else if (r->engine == FDN) {
    	param.fdn_matrix_type = (r->type == FDN_HOUSEHOLDER) ? FDN_HOUSEHOLDER : FDN_HADAMARD;
    	param.fdn_N           = (r->param1 < 43) ? 4 : ((r->param1 < 85) ? 8 : 16);
    	param.fdn_out_norm = (param.fdn_N == 16) ? 0.35355339f : ((param.fdn_N == 8) ? 0.5f : 0.70710678f);

        float rt60 = 0.35f * expf(d * 5.550f);
        for (uint8_t i = 0; i < FDN_MAX_N; i++)
        {
            float tau       = ((float)fdn_base_len[i] * param.target_size) / FX_SAMPLE_RATE;
            param.fdn_gain[i] = expf(-FX_LN1000 * tau / rt60);
        }
    }
}

void rev_init(ReverbFX *r, float *sdram_base)
{
    float *ptr  = sdram_base;
    r->predelayL      = alloc_delay_line(&ptr, REV_MAX_PREDELAY);
    r->predelayR      = alloc_delay_line(&ptr, REV_MAX_PREDELAY);
    r->hpL = r->hpR = 0.0f;
    r->lpL = r->lpR = 0.0f;
    r->tank_mem = ptr;

    for (uint8_t i = 0; i < REV_POOL_LINES; i++)
    {
        pool[i] = alloc_delay_line(&ptr, REV_POOL_MAX_LEN);
    }

    memset(&s_fv,  0, sizeof(s_fv));
    memset(&dattorro_param, 0, sizeof(dattorro_param));
    memset(&fdn_param, 0, sizeof(fdn_param));
    param.active_engine = 0xFF;
    rev_update_params(r);
}

void rev_process(ReverbFX *r, float *bufL, float *bufR, uint32_t frames)
{
    float preL[FX_BLOCK_SIZE], preR[FX_BLOCK_SIZE];

    rev_predelay(r, bufL, bufR, preL, preR, frames);
    rev_highpass(r, preL, preR, frames);
    rev_tank(r, preL, preR, bufL, bufR, frames);
    rev_lowpass(r, bufL, bufR, frames);
}
