#include "nnue.h"

#include <algorithm>
#include <cstdio>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define SB_NN_SSE2 1
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
#include <cpuid.h>
#include <immintrin.h>
#define SB_NN_AVX2 1  // a second copy for processors with AVX2, picked when the program starts
#endif
#endif

namespace sb {

int layout_features(const Layout& l, int base, int* out) {
    // Offsets relative to `base`: 0..27 plain ends, 28..34 double ends, 35..41 spinner open,
    // 42..48 spinner counts, 49 empty, 50..54 count mod 5, 55..65 count / 5.
    int n = 0;
    if (l.empty()) {
        out[n++] = base + 49;
        return n;
    }
    int plain[kNumPips] = {0};
    bool dbl[kNumPips] = {false};
    for (int i = 0; i < l.arm_count(); ++i) {
        const ArmEnd e = l.arm(i);
        if (e.dbl) dbl[e.pip] = true;
        else ++plain[e.pip];
    }
    for (int pip = 0; pip < kNumPips; ++pip) {
        if (plain[pip]) out[n++] = base + pip * 4 + std::min(plain[pip], 4) - 1;
        if (dbl[pip]) out[n++] = base + 28 + pip;
    }
    if (l.spinner_open()) out[n++] = base + 35 + l.spinner_pip();
    if (l.has_spinner() && l.arm_count() < 2) out[n++] = base + 42 + l.spinner_pip();
    const int c = l.count();
    out[n++] = base + 50 + c % 5;
    out[n++] = base + 55 + std::min(c / 5, 10);
    return n;
}

int nn_features(const Game& g, int* out) {
    int n = 0;
    const int p = g.to_move(), o = 1 - p;
    for (TileMask m = g.hand(p); m; m &= m - 1) out[n++] = first_tile(m);
    for (TileMask m = g.hand(o); m; m &= m - 1) out[n++] = 28 + first_tile(m);
    const Layout& l = g.layout();
    for (TileMask m = l.played(); m; m &= m - 1) out[n++] = 56 + first_tile(m);
    n += layout_features(l, 84, out + n);
    out[n++] = 150 + std::min(g.boneyard_size(), 14);
    return n;
}

#ifdef SB_NN_AVX2
namespace {
// Eight values at a time: the same additions and products in the same order as the SSE2 and plain
// versions (multiply, round, then add: no fused multiply-add), so the same result to the last bit.
__attribute__((target("avx2"))) float nn_eval_avx2(const NNWeights& w, const int* idx, int n) {
    static_assert(kNNH1 == 128 && kNNH2 == 32);
    const __m256 zero = _mm256_setzero_ps(), one = _mm256_set1_ps(1.0f);
    __m256 a[16];
    for (int j = 0; j < 16; ++j) a[j] = _mm256_loadu_ps(w.b1 + 8 * j);
    for (int i = 0; i < n; ++i) {
        const float* row = w.w1[idx[i]];
        for (int j = 0; j < 16; ++j) a[j] = _mm256_add_ps(a[j], _mm256_loadu_ps(row + 8 * j));
    }
    alignas(32) float h1[kNNH1];
    for (int j = 0; j < 16; ++j) _mm256_store_ps(h1 + 8 * j, _mm256_min_ps(one, _mm256_max_ps(zero, a[j])));
    int live[kNNH1], m = 0;
    for (int k = 0; k < kNNH1; ++k) {
        live[m] = k;
        m += h1[k] != 0.0f;
    }
    __m256 s0 = _mm256_loadu_ps(w.b2), s1 = _mm256_loadu_ps(w.b2 + 8), s2 = _mm256_loadu_ps(w.b2 + 16), s3 = _mm256_loadu_ps(w.b2 + 24);
    for (int i = 0; i < m; ++i) {
        const int k = live[i];
        const __m256 x = _mm256_set1_ps(h1[k]);
        const float* row = w.w2[k];
        s0 = _mm256_add_ps(s0, _mm256_mul_ps(x, _mm256_loadu_ps(row)));
        s1 = _mm256_add_ps(s1, _mm256_mul_ps(x, _mm256_loadu_ps(row + 8)));
        s2 = _mm256_add_ps(s2, _mm256_mul_ps(x, _mm256_loadu_ps(row + 16)));
        s3 = _mm256_add_ps(s3, _mm256_mul_ps(x, _mm256_loadu_ps(row + 24)));
    }
    alignas(32) float prod[kNNH2];
    _mm256_store_ps(prod, _mm256_mul_ps(_mm256_loadu_ps(w.w3), _mm256_min_ps(one, _mm256_max_ps(zero, s0))));
    _mm256_store_ps(prod + 8, _mm256_mul_ps(_mm256_loadu_ps(w.w3 + 8), _mm256_min_ps(one, _mm256_max_ps(zero, s1))));
    _mm256_store_ps(prod + 16, _mm256_mul_ps(_mm256_loadu_ps(w.w3 + 16), _mm256_min_ps(one, _mm256_max_ps(zero, s2))));
    _mm256_store_ps(prod + 24, _mm256_mul_ps(_mm256_loadu_ps(w.w3 + 24), _mm256_min_ps(one, _mm256_max_ps(zero, s3))));
    float y = w.b3;
    for (int j = 0; j < kNNH2; ++j) y += prod[j];
    return y;
}
// AVX2 in the processor and its registers saved by the operating system.
bool cpu_has_avx2() {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & (1u << 27)) || !(c & (1u << 28))) return false;  // OSXSAVE, AVX
    unsigned lo, hi;
    __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    if ((lo & 6) != 6) return false;
    return __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & (1u << 5));
}
const bool g_avx2 = cpu_has_avx2();
}  // namespace
#endif

#ifdef SB_NN_SSE2
// The same arithmetic as the plain loops below, four values at a time. Every value is still
// built by the same additions in the same order (and a product is rounded before it is added,
// never fused), so the result is the same to the last bit: only the time changes.
float nn_eval(const NNWeights& w, const int* idx, int n) {
#ifdef SB_NN_AVX2
    if (g_avx2) return nn_eval_avx2(w, idx, n);
#endif
    static_assert(kNNH1 % 32 == 0 && kNNH2 == 32);
    const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0f);
    alignas(16) float h1[kNNH1];
    for (int c = 0; c < kNNH1; c += 32) {  // 32 values (8 registers) per pass over the active rows
        __m128 a0 = _mm_loadu_ps(w.b1 + c), a1 = _mm_loadu_ps(w.b1 + c + 4), a2 = _mm_loadu_ps(w.b1 + c + 8),
               a3 = _mm_loadu_ps(w.b1 + c + 12), a4 = _mm_loadu_ps(w.b1 + c + 16), a5 = _mm_loadu_ps(w.b1 + c + 20),
               a6 = _mm_loadu_ps(w.b1 + c + 24), a7 = _mm_loadu_ps(w.b1 + c + 28);
        for (int i = 0; i < n; ++i) {
            const float* row = w.w1[idx[i]] + c;
            a0 = _mm_add_ps(a0, _mm_loadu_ps(row));
            a1 = _mm_add_ps(a1, _mm_loadu_ps(row + 4));
            a2 = _mm_add_ps(a2, _mm_loadu_ps(row + 8));
            a3 = _mm_add_ps(a3, _mm_loadu_ps(row + 12));
            a4 = _mm_add_ps(a4, _mm_loadu_ps(row + 16));
            a5 = _mm_add_ps(a5, _mm_loadu_ps(row + 20));
            a6 = _mm_add_ps(a6, _mm_loadu_ps(row + 24));
            a7 = _mm_add_ps(a7, _mm_loadu_ps(row + 28));
        }
        // min(max(x, 0), 1) with the operands in std::max / std::min order.
        _mm_store_ps(h1 + c, _mm_min_ps(one, _mm_max_ps(zero, a0)));
        _mm_store_ps(h1 + c + 4, _mm_min_ps(one, _mm_max_ps(zero, a1)));
        _mm_store_ps(h1 + c + 8, _mm_min_ps(one, _mm_max_ps(zero, a2)));
        _mm_store_ps(h1 + c + 12, _mm_min_ps(one, _mm_max_ps(zero, a3)));
        _mm_store_ps(h1 + c + 16, _mm_min_ps(one, _mm_max_ps(zero, a4)));
        _mm_store_ps(h1 + c + 20, _mm_min_ps(one, _mm_max_ps(zero, a5)));
        _mm_store_ps(h1 + c + 24, _mm_min_ps(one, _mm_max_ps(zero, a6)));
        _mm_store_ps(h1 + c + 28, _mm_min_ps(one, _mm_max_ps(zero, a7)));
    }
    int live[kNNH1], m = 0;  // the units that are not zero, in order
    for (int k = 0; k < kNNH1; ++k) {
        live[m] = k;
        m += h1[k] != 0.0f;
    }
    __m128 s0 = _mm_loadu_ps(w.b2), s1 = _mm_loadu_ps(w.b2 + 4), s2 = _mm_loadu_ps(w.b2 + 8), s3 = _mm_loadu_ps(w.b2 + 12),
           s4 = _mm_loadu_ps(w.b2 + 16), s5 = _mm_loadu_ps(w.b2 + 20), s6 = _mm_loadu_ps(w.b2 + 24), s7 = _mm_loadu_ps(w.b2 + 28);
    for (int i = 0; i < m; ++i) {
        const int k = live[i];
        const __m128 a = _mm_set1_ps(h1[k]);
        const float* row = w.w2[k];
        s0 = _mm_add_ps(s0, _mm_mul_ps(a, _mm_loadu_ps(row)));
        s1 = _mm_add_ps(s1, _mm_mul_ps(a, _mm_loadu_ps(row + 4)));
        s2 = _mm_add_ps(s2, _mm_mul_ps(a, _mm_loadu_ps(row + 8)));
        s3 = _mm_add_ps(s3, _mm_mul_ps(a, _mm_loadu_ps(row + 12)));
        s4 = _mm_add_ps(s4, _mm_mul_ps(a, _mm_loadu_ps(row + 16)));
        s5 = _mm_add_ps(s5, _mm_mul_ps(a, _mm_loadu_ps(row + 20)));
        s6 = _mm_add_ps(s6, _mm_mul_ps(a, _mm_loadu_ps(row + 24)));
        s7 = _mm_add_ps(s7, _mm_mul_ps(a, _mm_loadu_ps(row + 28)));
    }
    alignas(16) float prod[kNNH2];
    const __m128 s[8] = {s0, s1, s2, s3, s4, s5, s6, s7};
    for (int j = 0; j < 8; ++j)
        _mm_store_ps(prod + 4 * j, _mm_mul_ps(_mm_loadu_ps(w.w3 + 4 * j), _mm_min_ps(one, _mm_max_ps(zero, s[j]))));
    float y = w.b3;
    for (int j = 0; j < kNNH2; ++j) y += prod[j];
    return y;
}
#else
float nn_eval(const NNWeights& w, const int* idx, int n) {
    float h1[kNNH1];
    for (int k = 0; k < kNNH1; ++k) h1[k] = w.b1[k];
    for (int i = 0; i < n; ++i) {
        const float* row = w.w1[idx[i]];
        for (int k = 0; k < kNNH1; ++k) h1[k] += row[k];
    }
    for (int k = 0; k < kNNH1; ++k) h1[k] = std::min(std::max(h1[k], 0.0f), 1.0f);
    float h2[kNNH2];
    for (int j = 0; j < kNNH2; ++j) h2[j] = w.b2[j];
    for (int k = 0; k < kNNH1; ++k) {
        const float a = h1[k];
        if (a == 0.0f) continue;
        const float* row = w.w2[k];
        for (int j = 0; j < kNNH2; ++j) h2[j] += a * row[j];
    }
    float y = w.b3;
    for (int j = 0; j < kNNH2; ++j) y += w.w3[j] * std::min(std::max(h2[j], 0.0f), 1.0f);
    return y;
}
#endif

bool nn_save(const NNWeights& w, const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(&w, sizeof w, 1, f) == 1;
    std::fclose(f);
    return ok;
}

bool nn_load(NNWeights& w, const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    const bool ok = std::fread(&w, sizeof w, 1, f) == 1;
    std::fclose(f);
    return ok;
}

}  // namespace sb
