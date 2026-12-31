// Compile-only check of the current kudacc CL subset. Never submit on the Pi.
extern "C" __global__ void tile(int *out)
{
    __shared__ int scratch[128];
    int lane = threadIdx.x;
    scratch[lane] = lane;
    __syncthreads();
    out[blockIdx.x * blockDim.x + lane] = scratch[lane ^ 16];
}
