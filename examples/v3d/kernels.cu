// Small, standalone CUDA-subset inputs for kudacc --target raspi5.
extern "C" __global__ void pair_add(const float *x, const float *y, float *z, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) z[i] = x[i] + y[i];
}

extern "C" __global__ void pair_mul(const float *x, const float *y, float *z, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) z[i] = x[i] * y[i];
}

// One invocation reduces one contiguous chunk. Re-dispatch until one value remains.
extern "C" __global__ void chunk_sum(const float *x, float *out, int n)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    int start = 16 * i;
    if (start >= n) return;
    int stop = start + 16;
    if (stop > n) stop = n;
    float acc = 0.0f;
    for (int k = start; k < stop; ++k) acc += x[k];
    out[i] = acc;
}

extern "C" __global__ void matrix_bias(const float *left, const float *right,
                                       const float *bias, float *out,
                                       int rows, int cols, int depth)
{
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= rows * cols) return;
    int row = i / cols;
    int col = i - row * cols;
    float result = bias[col];
    for (int j = 0; j < depth; ++j)
        result += left[row * depth + j] * right[j * cols + col];
    out[i] = result;
}
