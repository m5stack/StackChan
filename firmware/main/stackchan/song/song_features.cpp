#include "stackchan/song/song_features.h"

#include "sdkconfig.h"

#if CONFIG_STACKCHAN_SONG_DETECTOR

#include <math.h>

#include <esp_heap_caps.h>

#include "stackchan/song/song_features_data.h"

namespace song {
namespace {

constexpr int NFFT = SONG_N_FFT;    // 512
constexpr int NBINS = SONG_N_BINS;  // 257
constexpr int NMELS = SONG_N_MELS;  // 32
constexpr int HOP = SONG_HOP;       // 320
constexpr int PAD = SONG_PAD;       // 256
constexpr int NWIN = SONG_WINDOW_SAMPLES;             // 16000
constexpr int PADLEN = NWIN + 2 * PAD;                // 16512
constexpr int NFULL = 1 + (PADLEN - NFFT) / HOP;      // 51 frames (pre-truncation)
constexpr int LOGN = 9;                               // log2(512)

// All scratch lives in PSRAM so the detector adds ~zero internal-RAM pressure
// (the TLS/esp-aes crypto path needs DMA-capable internal RAM; starving it breaks HTTPS).
bool s_init = false;         // initialization has been attempted
bool s_ready = false;        // initialization succeeded (all buffers live, tables built)
float* s_cos = nullptr;      // NFFT/2 twiddles
float* s_sin = nullptr;
uint16_t* s_rev = nullptr;   // NFFT bit-reversal
float* s_re = nullptr;       // NFFT FFT real
float* s_im = nullptr;       // NFFT FFT imag
float* s_padded = nullptr;   // PADLEN (~66KB)
float* s_logbuf = nullptr;   // NFULL*NMELS

void free_scratch() {
    heap_caps_free(s_cos);    s_cos = nullptr;
    heap_caps_free(s_sin);    s_sin = nullptr;
    heap_caps_free(s_rev);    s_rev = nullptr;
    heap_caps_free(s_re);     s_re = nullptr;
    heap_caps_free(s_im);     s_im = nullptr;
    heap_caps_free(s_padded); s_padded = nullptr;
    heap_caps_free(s_logbuf); s_logbuf = nullptr;
}

bool init_once() {
    if (s_init) {
        return s_ready;
    }
    s_init = true;
    s_cos = (float*)heap_caps_malloc(sizeof(float) * (NFFT / 2), MALLOC_CAP_SPIRAM);
    s_sin = (float*)heap_caps_malloc(sizeof(float) * (NFFT / 2), MALLOC_CAP_SPIRAM);
    s_rev = (uint16_t*)heap_caps_malloc(sizeof(uint16_t) * NFFT, MALLOC_CAP_SPIRAM);
    s_re = (float*)heap_caps_malloc(sizeof(float) * NFFT, MALLOC_CAP_SPIRAM);
    s_im = (float*)heap_caps_malloc(sizeof(float) * NFFT, MALLOC_CAP_SPIRAM);
    s_padded = (float*)heap_caps_malloc(sizeof(float) * PADLEN, MALLOC_CAP_SPIRAM);
    s_logbuf = (float*)heap_caps_malloc(sizeof(float) * NFULL * NMELS, MALLOC_CAP_SPIRAM);
    if (!s_cos || !s_sin || !s_rev || !s_re || !s_im || !s_padded || !s_logbuf) {
        // Free any partial allocations and stay un-ready so every later call
        // keeps returning false instead of running on half-null buffers.
        free_scratch();
        return false;
    }
    for (int i = 0; i < NFFT / 2; ++i) {
        float ang = -2.0f * (float)M_PI * (float)i / (float)NFFT;
        s_cos[i] = cosf(ang);
        s_sin[i] = sinf(ang);
    }
    for (int i = 0; i < NFFT; ++i) {
        int r = 0;
        for (int b = 0; b < LOGN; ++b) {
            if (i & (1 << b)) r |= (1 << (LOGN - 1 - b));
        }
        s_rev[i] = (uint16_t)r;
    }
    s_ready = true;
    return true;
}

// In-place iterative radix-2 DIT FFT (matches numpy rfft for the first NBINS bins).
void fft(float* re, float* im) {
    for (int i = 0; i < NFFT; ++i) {
        int j = s_rev[i];
        if (j > i) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= NFFT; len <<= 1) {
        int half = len >> 1;
        int step = NFFT / len;
        for (int i = 0; i < NFFT; i += len) {
            int k = 0;
            for (int j = 0; j < half; ++j) {
                float wr = s_cos[k], wi = s_sin[k];
                int a = i + j, b = a + half;
                float xr = re[b] * wr - im[b] * wi;
                float xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr; im[a] += xi;
                k += step;
            }
        }
    }
}

}  // namespace

bool ExtractFeatures(const int16_t* pcm, int8_t* out) {
    if (!init_once()) {
        return false;
    }

    // center=True, pad_mode='constant' (zeros).
    for (int i = 0; i < PAD; ++i) {
        s_padded[i] = 0.0f;
        s_padded[PAD + NWIN + i] = 0.0f;
    }
    for (int i = 0; i < NWIN; ++i) {
        s_padded[PAD + i] = (float)pcm[i] / 32768.0f;
    }

    float gmax = -1e30f;
    for (int t = 0; t < NFULL; ++t) {
        const float* seg = &s_padded[t * HOP];
        for (int i = 0; i < NFFT; ++i) {
            s_re[i] = seg[i] * g_song_hann[i];
            s_im[i] = 0.0f;
        }
        fft(s_re, s_im);
        float* lrow = &s_logbuf[t * NMELS];
        for (int m = 0; m < NMELS; ++m) {
            const float* fbrow = &g_song_melfb[m * NBINS];
            float acc = 0.0f;
            for (int k = 0; k < NBINS; ++k) {
                float p = s_re[k] * s_re[k] + s_im[k] * s_im[k];
                acc += fbrow[k] * p;
            }
            float lv = 10.0f * log10f(acc < 1e-10f ? 1e-10f : acc);
            lrow[m] = lv;
            if (lv > gmax) gmax = lv;
        }
    }

    // power_to_db top_db clamp uses the global max over ALL (pre-truncation) frames.
    const float floor = gmax - 80.0f;

    // Per-window standardization over the first N_FRAMES frames (training order).
    double sum = 0.0, sumsq = 0.0;
    const int N = SONG_N_FRAMES * NMELS;
    for (int t = 0; t < SONG_N_FRAMES; ++t) {
        float* lrow = &s_logbuf[t * NMELS];
        for (int m = 0; m < NMELS; ++m) {
            float v = lrow[m];
            if (v < floor) v = floor;
            lrow[m] = v;
            sum += v;
            sumsq += (double)v * v;
        }
    }
    float mean = (float)(sum / N);
    double vard = sumsq / N - (double)mean * (double)mean;
    float sd = sqrtf(vard < 0.0 ? 0.0f : (float)vard);
    float inv = 1.0f / (sd + (float)1e-5);

    for (int t = 0; t < SONG_N_FRAMES; ++t) {
        const float* lrow = &s_logbuf[t * NMELS];
        for (int m = 0; m < NMELS; ++m) {
            float z = (lrow[m] - mean) * inv;
            int q = (int)lrintf(z / SONG_IN_SCALE) + SONG_IN_ZP;
            if (q < -128) q = -128;
            else if (q > 127) q = 127;
            out[t * NMELS + m] = (int8_t)q;
        }
    }
    return true;
}

}  // namespace song

#endif  // CONFIG_STACKCHAN_SONG_DETECTOR
