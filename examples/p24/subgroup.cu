// Compile-only boundary for kudacc's V3D CL target.
extern "C" __global__ void adjacent(const int *input, int *output) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    output[i] = __shfl_xor_sync(0xffffffffu, input[i], 1);
}
