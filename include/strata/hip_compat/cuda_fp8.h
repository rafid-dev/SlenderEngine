#pragma once
// CUDA's FP8 names over HIP's (Inkling 2's NVFP4 scale quantizer, Gemma 4's FP8 KV cache).
#include <hip/hip_fp8.h>
typedef __hip_fp8_storage_t __nv_fp8_storage_t;
typedef __hip_fp8x2_storage_t __nv_fp8x2_storage_t;
#define __nv_cvt_fp8_to_halfraw __hip_cvt_fp8_to_halfraw
#define __nv_cvt_fp8x2_to_halfraw2 __hip_cvt_fp8x2_to_halfraw2
#define __nv_cvt_float_to_fp8 __hip_cvt_float_to_fp8
#define __NV_SATFINITE __HIP_SATFINITE
#define __NV_E4M3 __HIP_E4M3
