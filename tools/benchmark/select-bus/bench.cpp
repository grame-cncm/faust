#include <algorithm>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

#define NOINLINE __attribute__((noinline))
#define FAUSTFLOAT float
#define RESTRICT __restrict__

using Fn   = void (*)(int, float**, float**);
using List = std::vector<std::pair<const char*, Fn>>;
template <int K>
void add_faust(List&);

// The -vec tail uses the wrapping subtraction helper from the generated prelude.
inline int faust_wrap_sub(int a, int b)
{ return int((unsigned)a - (unsigned)b); }
#include "kernels.h"

template <int K>
NOINLINE void frames(int n, float** in, float** out)
{
    for (int i = 0; i < n; ++i) {
        float** src = in + 1 + (in[0][i] >= 1.f ? K : 0);
        for (int c = 0; c < K; ++c) {
            out[c][i] = src[c][i];
        }
    }
}

inline void channel(int n, const float* __restrict s, const float* __restrict a,
                    const float* __restrict b, float* __restrict y)
{
    for (int i = 0; i < n; ++i) {
        y[i] = s[i] >= 1.f ? b[i] : a[i];
    }
}

template <int K>
NOINLINE void planar(int n, float** in, float** out)
{
    for (int c = 0; c < K; ++c) {
        channel(n, in[0], in[1 + c], in[1 + K + c], out[c]);
    }
}
#ifdef __ARM_NEON
// Unroll across samples. Reuse the mask across G neighboring channels.
template <int K, int G>
NOINLINE void neon(int n, float** in, float** out)
{
    const float* s = in[0];
    for (int c = 0; c < K; c += G) {
        int i = 0;
        for (; i <= n - 16; i += 16) {
            uint32x4_t mask[4];
#if defined(__clang__)
#pragma clang loop unroll(full)
#elif defined(__GNUC__)
#pragma GCC unroll 4
#endif
            for (int j = 0; j < 4; ++j) {
                mask[j] = vcgeq_f32(vld1q_f32(s + i + 4 * j), vdupq_n_f32(1));
            }
#if defined(__clang__)
#pragma clang loop unroll(full)
#elif defined(__GNUC__)
#pragma GCC unroll 4
#endif
            for (int k = 0; k < G; ++k) {
                const float *a = in[1 + c + k] + i, *b = in[1 + K + c + k] + i;
                float*       y = out[c + k] + i;
#if defined(__clang__)
#pragma clang loop unroll(full)
#elif defined(__GNUC__)
#pragma GCC unroll 4
#endif
                for (int j = 0; j < 4; ++j) {
                    vst1q_f32(y + 4 * j,
                              vbslq_f32(mask[j], vld1q_f32(b + 4 * j), vld1q_f32(a + 4 * j)));
                }
            }
        }
        for (int k = 0; k < G; ++k) {
            for (int j = i; j < n; ++j) {
                out[c + k][j] = in[1 + c + k + (s[j] >= 1.f ? K : 0)][j];
            }
        }
    }
}
#endif

// Locate constant runs at audio rate. Fall back to vector selection on dense transitions.
template <int K>
NOINLINE void runs(int n, float** in, float** out)
{
    int          ends[64], r = 0;
    const float* s = in[0];
    bool         b = s[0] >= 1.f;
    for (int i = 1; i < n; ++i) {
        if ((s[i] >= 1.f) != b) {
            if (r + 1 >= std::min(64, std::max(1, n / 32))) {
#ifdef __ARM_NEON
                neon<K, 1>(n, in, out);
#else
                planar<K>(n, in, out);
#endif
                return;
            }
            ends[r++] = i;
            b         = !b;
        }
    }
    ends[r++] = n;
    int start = 0;
    for (int t = 0; t < r; ++t) {
        float** src = in + 1 + (s[start] >= 1.f ? K : 0);
        for (int c = 0; c < K; ++c) {
            std::memcpy(out[c] + start, src[c] + start, sizeof(float) * (ends[t] - start));
        }
        start = ends[t];
    }
}

struct Block {
    std::vector<float>  data;
    std::vector<float*> in, out;
    Block(int k, int n, int mode, std::mt19937& rng)
        : data((3 * k + 1) * (n + 16)), in(2 * k + 1), out(k)
    {
        for (int j = 0; j < 3 * k + 1; ++j) {
            float* p = data.data() + j * (n + 16);
            if (j <= 2 * k) {
                in[j] = p;
            } else {
                out[j - 2 * k - 1] = p;
            }
            for (int i = 0; i < n; ++i) {
                p[i] = float(int(rng())) * 0x1p-31f;
            }
        }
        for (int i = 0; i < n; ++i) {
            in[0][i] = float(mode == 0   ? (rng() & 1)
                             : mode == 1 ? (i & 1)
                             : mode == 2 ? (((i + 17) / 64) & 1)
                                         : 1);
        }
    }

    void check(const char* name, Fn fn, int n)
    {
        int width = int(out.size());
        for (auto p : out) {
            std::fill_n(p, n, 0.0f);
        }
        fn(n, in.data(), out.data());
        for (int c = 0; c < width; ++c) {
            for (int i = 0; i < n; ++i) {
                auto src = in[1 + c + (in[0][i] >= 1.f ? width : 0)];
                if (std::memcmp(out[c] + i, src + i, sizeof(float))) {
                    std::fprintf(stderr, "Mismatch %s, width %d, frames %d, channel %d, frame %d\n",
                                 name, width, n, c, i);
                    std::exit(1);
                }
            }
        }
    }
};

using Clock = std::chrono::steady_clock;
volatile float sink;

template <int K>
void bench(bool stream, int reps)
{
    List fs;
    add_faust<K>(fs);
    fs.emplace_back("frames", frames<K>);
    fs.emplace_back("planar", planar<K>);
#ifdef __ARM_NEON
    fs.emplace_back("neon1", neon<K, 1>);
    fs.emplace_back("neon2", neon<K, 2>);
    fs.emplace_back("neon4", neon<K, 4>);
#endif
    fs.emplace_back("runs", runs<K>);
    std::mt19937 rng(4217 + K);
    // Check selection bit for bit before timing, including arbitrary float payloads and tails.
    for (int n : {1, 7, 31, 32, 63, 64, 127, 128, 129, 256, 513, 1024}) {
        Block       b(K, n, 0, rng);
        const float switches[] = {-1.f, 0.f, 0.99999f, 1.f, 1.001f, 2.f, NAN};
        for (int j = 0; j < n; ++j) {
            b.in[0][j] = switches[j % 7];
            for (int c = 1; c <= 2 * K; ++c) {
                b.in[c][j] = std::bit_cast<float>(std::uint32_t(rng()));
            }
        }
        for (const auto& [name, fn] : fs) {
            b.check(name, fn, n);
        }
    }
    for (int n : {64, 256, 1024}) {
        for (int mode = 0; mode < 4; ++mode) {
            if (stream && (n != 256 || mode == 1 || mode == 3)) {
                continue;
            }
            // Rotate through roughly 64 MiB or reuse the same block for every call.
            int                nb = stream ? ((64 << 20) / ((3 * K + 1) * 4 * (n + 16))) : 1;
            std::vector<Block> blocks;
            blocks.reserve(nb);
            for (int j = 0; j < nb; ++j) {
                blocks.emplace_back(K, n, mode, rng);
            }
            int iters = stream ? nb : std::max(12, 1200000 / (K * n));
            // Warm up once, then shuffle the order in each measured round.
            for (int round = -1; round < reps; ++round) {
                std::shuffle(fs.begin(), fs.end(), rng);
                for (const auto& [name, fn] : fs) {
                    blocks.front().check(name, fn, n);
                    auto t = Clock::now();
                    for (int i = 0; i < iters; ++i) {
                        auto& x = blocks[stream ? i : 0];
                        fn(n, x.in.data(), x.out.data());
                    }
                    double ns =
                        std::chrono::duration<double, std::nano>(Clock::now() - t).count() / iters;
                    sink = blocks.back().out[0][n - 1];
                    if (round >= 0) {
                        printf("%s,%d,%d,%s,%s,%d,%.4f\n", stream ? "stream" : "warm", K, n,
                               mode == 0   ? "random"
                               : mode == 1 ? "alternating"
                               : mode == 2 ? "step64"
                                           : "constant",
                               name, round, ns);
                    }
                }
            }
            fflush(stdout);
        }
    }
}

int main(int argc, char** argv)
{
    int reps = argc > 1 ? atoi(argv[1]) : 9;
    puts("buffers,width,frames,switch,kernel,round,ns");
    for (bool stream : {false, true}) {
        bench<8>(stream, reps);
        bench<32>(stream, reps);
        bench<64>(stream, reps);
        bench<128>(stream, reps);
    }
}
