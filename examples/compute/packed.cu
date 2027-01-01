// Launch a grid smaller than the number of four-word records. Thread t
// handles records t, t+stride, ... . Each store rotates the four components.
extern "C" __global__ void rotate4(const float4 *source, float4 *dest,
                                   const float *gain, int records)
{
    const int first = blockDim.x * blockIdx.x + threadIdx.x;
    const int stride = blockDim.x * gridDim.x;
    const float scale = gain ? *gain : 1.0f;
    for (int i = first; i < records; i += stride) {
        const float4 v = source[i];
        dest[i] = make_float4(v.y * scale, v.z * scale, v.w * scale, v.x * scale);
    }
}
