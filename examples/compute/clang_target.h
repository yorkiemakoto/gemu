// Compiler-only declarations for the supported one-dimensional CUDA subset.
// No host implementation, runtime library or emulated operator is linked.
#pragma once

#if defined(__AMDGCN__)
#define __global__ __attribute__((amdgpu_kernel, amdgpu_flat_work_group_size(128, 128)))
struct Index1D { unsigned x; };
#define blockIdx  Index1D{__builtin_amdgcn_workgroup_id_x()}
#define threadIdx Index1D{__builtin_amdgcn_workitem_id_x()}
#define blockDim  Index1D{128}
#define gridDim   Index1D{__builtin_amdgcn_grid_size_x() / blockDim.x}
#elif defined(__CUDA__)
#define __global__ __attribute__((global))
#include <__clang_cuda_builtin_vars.h>
#else
#error "Compile for NVPTX or AMDGPU with generate.py"
#endif

// Match the alignment of a four-component global transfer.
struct alignas(16) float4 { float x, y, z, w; };
#if defined(__CUDA__)
__attribute__((device))
#endif
static inline float4 make_float4(float x, float y, float z, float w) {
    return {x, y, z, w};
}
