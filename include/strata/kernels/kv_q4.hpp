// include/strata/kernels/kv_q4.hpp - Q4_0 KV storage with Walsh-Hadamard rotation for the QSA layers (`--kv q4_0`).
//
// From PR #21 (code-martin). K and V are rotated by the orthonormal 256-point Hadamard matrix H before they are
// quantized to ggml's q4_0 (32 values per block: an fp16 scale + 16 bytes of 4-bit codes, 144 B per head per cell,
// 576 B per cell for K and V of both heads, vs 1,056 B in INT8). The rotation spreads a head's outlier channels
// over all 256 dimensions, which is what makes 4 bits usable. The query is rotated the same way, so
// <Hq, Hk> = <q, k> and the scores are unchanged, and the attention output (a mix of rotated values) is rotated
// back with H (self-inverse). What is lossy is the 4-bit rounding itself: measured, not assumed, in
// bench/results/2026-09-27-kv-q4.
//
// With KV streaming (--kv-resident) the codes live in the host copy and the resident slots like INT8's (KvHostPools
// k_q4/v_q4, the same block granule), so both options combine.
#pragma once

#include "strata/kernels/qsa.hpp"

#include <cstdint>

namespace strata::kernels {

inline constexpr int QK4_0 = 32;
inline constexpr int QK_NVFP4 = 128;

#pragma pack(push, 1)
struct block_q4_0 {
    uint16_t d;             // scale (fp16 bits)
    uint8_t qs[QK4_0 / 2];  // 32 4-bit codes: element j in the low nibble of qs[j], j + 16 in the high one
};
struct block_nvfp4_128 {
    uint8_t qs[64];         // 8 sub-blocks of 8 bytes (16 E2M1 nibbles: lo = 2j, hi = 2j+1)
    uint8_t sc[8];          // 8 UE4M3 micro-scales (1 per 16 elements)
    float gs;               // FP32 per-128 global scale = max(|x|) / (6.0f * 448.0f)
    uint32_t pad;           // 16-byte alignment
};
#pragma pack(pop)

static_assert(sizeof(block_q4_0) == 18, "block_q4_0 must be 18 bytes");
static_assert(sizeof(block_nvfp4_128) == 80, "block_nvfp4_128 must be 80 bytes");

/// Bytes per cell and KV head: 8 blocks of 32 for head_dim 256 -> 144.
inline uint64_t kv_q4_bytes_per_head(int head_dim) { return (uint64_t) (head_dim / QK4_0) * sizeof(block_q4_0); }

/// Bytes per cell (one token, one layer): K and V of every KV head.
inline uint64_t kv_q4_bytes_per_cell(const QsaShapes& s) {
    return (uint64_t) s.n_head_kv * kv_q4_bytes_per_head((int) s.head_dim) * 2;
}

/// Native NVFP4 (E2M1 + UE4M3/16 + FP32 global scale, no Hadamard rotation): 2 blocks of 128 for head_dim 256 -> 160 B.
inline uint64_t kv_nvfp4_bytes_per_head(int head_dim) { return (uint64_t) (head_dim / QK_NVFP4) * sizeof(block_nvfp4_128); }

/// Native NVFP4 bytes per cell (one token, one layer): K and V of every KV head (640 B for Qwen4).
inline uint64_t kv_nvfp4_bytes_per_cell(const QsaShapes& s) {
    return (uint64_t) s.n_head_kv * kv_nvfp4_bytes_per_head((int) s.head_dim) * 2;
}

/// Orthonormal Fast Walsh-Hadamard Transform of rows of 256 floats (scale 1/16): its own inverse.
void fwht256_cuda(const float* src, float* dst, int64_t n_rows, void* stream);
inline void fwht256_inplace_cuda(float* data, int64_t n_rows, void* stream) { fwht256_cuda(data, data, n_rows, stream); }

/// Append the (already rotated) cell at step[kStepPos]. With a host copy (KV streaming) it is written there too,
/// and to VRAM only if its block is resident.
void kv_append_q4_step(uint8_t* k_q4, uint8_t* v_q4, const int32_t* page_table, const int32_t* step,
                       const float* kcur, const float* vcur, const QsaShapes& s, void* stream,
                       const KvHostPools* host = nullptr);

void kv_append_q4_steps(uint8_t* k_q4, uint8_t* v_q4, const int32_t* page_table, const int32_t* step,
                        int step_stride, int n_steps, const float* kcur, const float* vcur, const QsaShapes& s,
                        void* stream, const KvHostPools* host = nullptr);

/// The prompt path: T consecutive (rotated) cells from pos0, K/V [T, n_head_kv, 256]; also into `stage` (identity
/// layout, the one-layer staging pool of a streamed session) when given.
void kv_append_q4(uint8_t* k_q4, uint8_t* v_q4, const int32_t* page_table, int64_t pos0, int64_t T, const float* K,
                  const float* V, const QsaShapes& s, void* stream, const KvHostPools* host = nullptr,
                  const KvHostPools* stage = nullptr);

/// Gather step[kStepWidth] cells named by `ids` into FP16 scratch [id][kv_head][head_dim] (still rotated).
void kv_gather_q4_step(const uint8_t* k_q4, const uint8_t* v_q4, const int32_t* page_table, const int32_t* ids,
                       const int32_t* step, int64_t max_ids, const QsaShapes& s, uint16_t* k_scratch,
                       uint16_t* v_scratch, void* stream);

/// Native NVFP4 (unrotated E2M1 + UE4M3/16 + FP32 global scale) append & gather.
void kv_append_nvfp4_step(uint8_t* k_q4, uint8_t* v_q4, const int32_t* page_table, const int32_t* step,
                          const float* kcur, const float* vcur, const QsaShapes& s, void* stream,
                          const KvHostPools* host = nullptr);

void kv_append_nvfp4_steps(uint8_t* k_q4, uint8_t* v_q4, const int32_t* page_table, const int32_t* step,
                           int step_stride, int n_steps, const float* kcur, const float* vcur, const QsaShapes& s,
                           void* stream, const KvHostPools* host = nullptr);

void kv_append_nvfp4(uint8_t* k_q4, uint8_t* v_q4, const int32_t* page_table, int64_t pos0, int64_t T, const float* K,
                     const float* V, const QsaShapes& s, void* stream, const KvHostPools* host = nullptr,
                     const KvHostPools* stage = nullptr);

void kv_gather_nvfp4_step(const uint8_t* k_q4, const uint8_t* v_q4, const int32_t* page_table, const int32_t* ids,
                          const int32_t* step, int64_t max_ids, const QsaShapes& s, uint16_t* k_scratch,
                          uint16_t* v_scratch, void* stream);

#if defined(__CUDACC__) || defined(__HIPCC__)
__device__ __forceinline__ float nvfp4_e2m1_to_f32(uint32_t nib) {
    // 2 * {0, 0.5, 1, 1.5, 2, 3, 4, 6} = {0, 1, 2, 3, 4, 6, 8, 12} packed in 1 register constant (zero LDL)
    const float v = (float) ((int) ((0xC8643210u >> ((nib & 7u) << 2)) & 0xFu)) * 0.5f;
    return (nib & 8u) ? -v : v;
}

__device__ __forceinline__ int8_t nvfp4_e2m1_to_i8x2(uint32_t nib) {
    const int m = (int) ((0xC8643210u >> ((nib & 7u) << 2)) & 0xFu);
    return (nib & 8u) ? (int8_t) (-m) : (int8_t) m;
}

__device__ __forceinline__ float nvfp4_ue4m3_to_f32(uint8_t x) {
    if (x == 0 || x == 0x7F) return 0.0f;
    const uint32_t e = (x >> 3) & 0xFu;
    const uint32_t m = x & 0x7u;
    if (e == 0) return (float) m * 0.001953125f;
    return __uint_as_float(((e + 120u) << 23) | (m << 20));
}

__device__ __forceinline__ uint8_t nvfp4_f32_to_ue4m3(float x) {
    if (!(x > 0.0f)) return 0;
    if (x >= 448.0f) return 0x7E;
    const uint32_t bits = __float_as_uint(x);
    const int exp_unbiased = (int) ((bits >> 23) & 0xFFu) - 127;
    if (exp_unbiased < -10) return 0;
    if (exp_unbiased < -6) {
        int q = (int) rintf(x * 512.0f);
        if (q <= 0) return 0;
        if (q >= 8) return 0x08;
        return (uint8_t) q;
    }
    const uint32_t mant = bits & 0x7FFFFFu;
    uint32_t e = (uint32_t) (exp_unbiased + 7);
    const uint32_t rem = mant & 0xFFFFFu;
    uint32_t m3 = mant >> 20;
    if (rem > 0x80000u || (rem == 0x80000u && (m3 & 1u))) {
        ++m3;
        if (m3 == 8u) { m3 = 0u; ++e; }
    }
    if (e >= 15u && m3 >= 7u) return 0x7Eu;
    return (uint8_t) ((e << 3) | m3);
}

__device__ __forceinline__ uint32_t nvfp4_f32_to_e2m1(float v) {
    const uint32_t sgn = (v < 0.0f) ? 8u : 0u;
    const float a = fabsf(v);
    uint32_t c;
    if (a <= 0.25f)      c = 0u;
    else if (a < 0.75f)  c = 1u;
    else if (a <= 1.25f) c = 2u;
    else if (a < 1.75f)  c = 3u;
    else if (a <= 2.5f)  c = 4u;
    else if (a < 3.5f)   c = 5u;
    else if (a <= 5.0f)  c = 6u;
    else                 c = 7u;
    return sgn | c;
}

// One warp (32 lanes) quantizes 128 floats -> 1 block_nvfp4_128 (4 consecutive floats per lane).
__device__ __forceinline__ void nvfp4_quant_128(const float* __restrict__ src128, int lane,
                                                uint16_t& packed_u16, uint8_t& dc_out, float& gs_out) {
    const float4 v = *reinterpret_cast<const float4*>(src128 + lane * 4);
    float smax = fmaxf(fmaxf(fabsf(v.x), fabsf(v.y)), fmaxf(fabsf(v.z), fabsf(v.w)));
    smax = fmaxf(smax, __shfl_xor_sync(0xffffffffu, smax, 1));
    smax = fmaxf(smax, __shfl_xor_sync(0xffffffffu, smax, 2));
    float hmax = smax;
    hmax = fmaxf(hmax, __shfl_xor_sync(0xffffffffu, hmax, 4));
    hmax = fmaxf(hmax, __shfl_xor_sync(0xffffffffu, hmax, 8));
    hmax = fmaxf(hmax, __shfl_xor_sync(0xffffffffu, hmax, 16));
    const float gs = hmax * (1.0f / (6.0f * 448.0f));
    const float inv_gs = gs > 0.0f ? (1.0f / gs) : 0.0f;
    const uint8_t dc = nvfp4_f32_to_ue4m3(smax * inv_gs * (1.0f / 6.0f));
    const float eff = nvfp4_ue4m3_to_f32(dc) * gs;
    const float inv = eff > 0.0f ? (1.0f / eff) : 0.0f;
    const uint8_t b0 = (uint8_t) (nvfp4_f32_to_e2m1(v.x * inv) | (nvfp4_f32_to_e2m1(v.y * inv) << 4));
    const uint8_t b1 = (uint8_t) (nvfp4_f32_to_e2m1(v.z * inv) | (nvfp4_f32_to_e2m1(v.w * inv) << 4));
    packed_u16 = (uint16_t) b0 | ((uint16_t) b1 << 8);
    dc_out = dc;
    gs_out = gs;
}

__device__ __forceinline__ void nvfp4_store_128(uint8_t* pool, long long row, int b, int lane,
                                                uint16_t packed_u16, uint8_t dc, float gs) {
    block_nvfp4_128* blk = reinterpret_cast<block_nvfp4_128*>(pool + row * (long long) sizeof(block_nvfp4_128) * 2) + b;
    *reinterpret_cast<uint16_t*>(blk->qs + lane * 2) = packed_u16;
    if ((lane & 3) == 0) blk->sc[lane >> 2] = dc;
    if (lane == 0) { blk->gs = gs; blk->pad = 0u; }
}
#endif

}  // namespace strata::kernels
