/* One KUDA application for EwokOS and the host. All references live in verify.py. */
#include <kuda.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(call) do { \
    CUresult rc = (call); \
    if (rc) { printf("FAIL line=%d status=%d %s\n", __LINE__, rc, #call); return 1; } \
} while (0)

enum { WORDS = 2112, BYTES = 4 * WORDS };
static uint32_t scratch[WORDS];
static CUdeviceptr base[4];
static FILE *input, *output;
static CUstream stream;
static unsigned launches;

static int reset(void) {
    for (unsigned i = 0; i < 4; ++i) {
        if (fread(scratch, 1, BYTES, input) != BYTES) return 1;
        CHECK(kuMemcpyHtoD(base[i], scratch, BYTES));
#ifdef GEMU_BATCH
        if (i == 3) printf("sample=%08x%08x%08x%08x\n", scratch[WORDS-8], scratch[WORDS-7],
                           scratch[WORDS-6], scratch[WORDS-5]);
#endif
    }
    return 0;
}

static int launch(CUmodule module, const char *name, unsigned grid, unsigned block, void **args) {
    CUfunction fn;
    CHECK(kuModuleGetFunction(&fn, module, name));
    CHECK(kuLaunchKernel(fn, grid, 1, 1, block, 1, 1, 0, stream, args, NULL));
    CHECK(kuStreamSynchronize(stream));
    CHECK(kuCtxSynchronize());
    for (unsigned i = 0; i < 4; ++i) {
        CHECK(kuMemcpyDtoH(scratch, base[i], BYTES));
        if (fwrite(scratch, 1, BYTES, output) != BYTES) return 1;
    }
    printf("done=%u entry=%s sync=0\n", ++launches, name);
    return 0;
}

#define RUN(mod, name, grid, block, ...) do { \
    void *args[] = {__VA_ARGS__}; \
    if (launch(mod, name, grid, block, args)) return 1; \
} while (0)

static int exercise(void) {
    CUmodule ops, probes;
    CHECK(kuModuleLoad(&ops, "ops.v3d"));
    CHECK(kuModuleLoad(&probes, "probes.v3d"));
    CHECK(kuStreamCreate(&stream, 0));
    for (unsigned i = 0; i < 4; ++i) CHECK(kuMemAlloc(&base[i], BYTES));
    CUdeviceptr a = base[0] + 4, b = base[1] + 8, c = base[2] + 12, d = base[3] + 16;
    int n = 1003;
    if (reset()) return 1;
    RUN(ops, "vec_add", 4, 256, &a, &b, &c, &n);
    RUN(ops, "vec_mul", 8, 128, &c, &b, &c, &n);
    RUN(ops, "vec_add", 8, 128, &a, &c, &d, &n);
    // A dependent three-pass reduction, retaining all intermediates.
    if (reset()) return 1;
    RUN(probes, "chunk_sum", 1, 128, &a, &b, &n);
    n = 63;
    RUN(probes, "chunk_sum", 1, 128, &b, &c, &n);
    n = 4;
    RUN(probes, "chunk_sum", 1, 128, &c, &d, &n);
    if (reset()) return 1;
    int rows = 131, depth = 11;
    CUdeviceptr none = 0;
    RUN(ops, "gemv", 2, 128, &a, &b, &c, &d, &rows, &depth);
    RUN(ops, "gemv", 2, 128, &a, &b, &none, &d, &rows, &depth);
    if (reset()) return 1;
    rows = 17;
    int cols = 9;
    RUN(ops, "gemm", 2, 128, &a, &b, &c, &d, &rows, &cols, &depth);
    if (reset()) return 1;
    n = 2049;
    RUN(probes, "argmax_f32_parts", 4, 256, &a, &n, &b);
    if (reset()) return 1;
    n = 1003;
    RUN(probes, "atomic_hist", 8, 128, &a, &b, &n);
    if (reset()) return 1;
    n = 259;
    RUN(probes, "exchange", 3, 128, &a, &b, &c, &n);
    if (reset()) return 1;
    int row = 1, k = 256;
    RUN(ops, "q8_0_row", 1, 128, &a, &b, &row, &k);
    if (reset()) return 1;
    RUN(ops, "q4_0_row", 1, 128, &a, &b, &row, &k);
#ifdef GEMU_BATCH
    if (reset()) return 1;
    n = 259;
    RUN(probes, "tickets", 3, 128, &a, &b, &c, &n);
#ifdef __ewokos__
    extern int time_q6;
    time_q6 = 1;
#endif
#endif
    if (reset()) return 1;
    rows = 17;
    k = 512;
    RUN(ops, "q6k_gemv", 1, 128, &a, &b, &c, &rows, &k);
    for (unsigned i = 0; i < 4; ++i) CHECK(kuMemFree(base[i]));
    CHECK(kuStreamDestroy(stream));
    CHECK(kuModuleUnload(probes));
    CHECK(kuModuleUnload(ops));
    return 0;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(kuInit(0));
    CUdevice dev;
    CHECK(kuDeviceGet(&dev, 0));
    char name[80];
    CHECK(kuDeviceGetName(name, sizeof name, dev));
    printf("device=%s\n", name);
    CUcontext ctx;
    CHECK(kuCtxCreate(&ctx, 0, dev));
    input = fopen("input.bin", "rb");
    output = fopen("output.bin", "wb");
    int failed = !input || !output || exercise();
    if (input) fclose(input);
    if (output && fclose(output)) failed = 1;
    CHECK(kuCtxDestroy(ctx));
    if (!failed) printf("PASS launches=%u fallback=none\n", launches);
    return failed;
}
