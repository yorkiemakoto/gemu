// The loop bounds and recurrence multiplier come from ordinary uniforms.
// One wave is enough to expose serial ALU and indexed-read dependencies.
extern "C" __global__ void __launch_bounds__(16) minimal(int *out, int n)
{
    int i = threadIdx.x;
    if (i < n) out[i] = i;
}

extern "C" __global__ void __launch_bounds__(16) chain(const int *x, int *out, int n, int m)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int a = x[i];
    for (int j = 0; j < n; ++j) {
        a = (a * m + 1) & 65535;
        a = (a * m + 3) & 65535;
        a = (a * m + 5) & 65535;
        a = (a * m + 7) & 65535;
    }
    out[i] = a;
}

extern "C" __global__ void __launch_bounds__(16) four(const int *x, int *out, int n, int m)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int a = x[i], b = a + 1, c = a + 2, d = a + 3;
    for (int j = 0; j < n; ++j) {
        a = (a * m + 1) & 65535;
        b = (b * m + 3) & 65535;
        c = (c * m + 5) & 65535;
        d = (d * m + 7) & 65535;
    }
    out[i] = a + b + c + d;
}

extern "C" __global__ void __launch_bounds__(16) chase(const int *x, int *out, int n)
{
    int i = threadIdx.x;
    int p = i;
    for (int j = 0; j < n; ++j) p = x[p];
    out[i] = p;
}

extern "C" __global__ void gather(const int *x, int *out, int n, int mask, int stride)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int step = gridDim.x * blockDim.x;
    int sum = 0;
    for (int j = 0; j < n; ++j) {
        sum += x[((i + j * step) * stride) & mask];
    }
    out[i] = sum;
}

// step divides mask+1. No two threads write the same element.
extern "C" __global__ void stream(const int *x, int *out, int n, int mask)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int step = gridDim.x * blockDim.x;
    for (int j = 0; j < n; ++j) {
        int p = (i + j * step) & mask;
        out[p] = x[p] + j;
    }
}
