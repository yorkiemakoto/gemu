// Two rounds. Every invocation participates, even outside the logical output.
extern "C" __global__ void exchange(int *a, int *b, int *out, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    a[i] = i * 7 + 3;
    __threadfence();
    __syncthreads();
    b[i] = a[i ^ 16] + 5;
    __threadfence();
    __syncthreads();
    if (i < n) out[i] = b[i ^ 64];
}

// The old values form a permutation. No lane order is prescribed.
extern "C" __global__ void tickets(int *counts, int *one, int *three, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) {
        one[i] = atomicAdd(&counts[0], 1);
        three[i] = atomicAdd(&counts[1], 3);
    }
}

extern "C" __global__ void __launch_bounds__(32) coords(int *out, int n)
{
    int x = blockIdx.x * blockDim.x + threadIdx.x;
    int y = blockIdx.y * blockDim.y + threadIdx.y;
    int z = blockIdx.z * blockDim.z + threadIdx.z;
    int i = x + gridDim.x * blockDim.x * (y + gridDim.y * blockDim.y * z);
    if (i < n) out[i] = x + 256 * y + 65536 * z;
}
