/* The test client calls the external KUDA driver API only. */
#include <kuda.h>
#include <kuda_sim.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ASSERT(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)
#define OK(call) ASSERT((call) == KUDA_SUCCESS)
#define LAUNCH(args) kuLaunchKernel(fn, 1, 1, 1, 128, 1, 1, 0, NULL, args, NULL)

static void forbidden_callback(const void *params) {
    (void)params;
    abort();
}

int main(int argc, char **argv) {
    ASSERT(argc == 2);
    if (!strcmp(argv[1], "invalid")) {
        ASSERT(kuInit(0) == KUDA_ERROR_INVALID_DEVICE);
        return 0;
    }
    if (!strcmp(argv[1], "disabled")) {
        ASSERT(kuInit(0) == KUDA_ERROR_NO_DEVICE);
        return 0;
    }
    CUcontext ctx, other;
    CUmodule mod;
    CUfunction fn;
    CUdevice dev;
    CUdeviceptr x, y, z;
    size_t total, available;
    char name[32];
    ASSERT(kuInit(1) == KUDA_ERROR_INVALID_VALUE);
    OK(kuInit(0));
    OK(kuDeviceGet(&dev, 0));
    OK(kuDeviceGetName(name, sizeof name, dev));
    ASSERT(!strcmp(name, "GEMU (V3D 7.1)"));
    OK(kuCtxCreate(&ctx, 0, dev));
    OK(kuMemGetInfo(&available, &total));
    ASSERT(available == total && total == (256u << 20));
    ASSERT(kuMemAlloc(&x, total + 1) == KUDA_ERROR_OUT_OF_MEMORY);
    ASSERT(kuMemAlloc(&x, 0) == KUDA_ERROR_INVALID_VALUE);
    OK(kuMemAlloc(&x, 8));
    OK(kuMemAlloc(&y, 8));
    OK(kuMemAlloc(&z, 8));
    OK(kuMemGetInfo(&available, &total));
    ASSERT(available == total - 24);
    OK(kuMemsetD32(x, 0x40400000, 2)); /* 3 */
    OK(kuMemcpyDtoD(y, x, 8));
    float five = 5, out[2];
    OK(kuMemcpyHtoD(y + 4, &five, 4));
    ASSERT(kuMemcpyHtoD(y + 5, &five, 4) == KUDA_ERROR_INVALID_VALUE);
    OK(kuMemsetD8(z, 0, 8));
    const struct kuda_sim_kernel callback = {.name = "pair_add", .invoke = forbidden_callback};
    const struct kuda_sim_module sim = {KUDA_SIM_MODULE_MAGIC, 1, &callback};
    ASSERT(kuModuleLoadData(&mod, &sim) == KUDA_ERROR_NOT_SUPPORTED);
    OK(kuModuleLoad(&mod, argv[1]));
    ASSERT(kuModuleGetFunction(&fn, mod, "absent") == KUDA_ERROR_NOT_FOUND);
    OK(kuModuleGetFunction(&fn, mod, "pair_add"));
    int n = 2;
    void *args[] = {&x, &y, &z, &n};
    OK(kuCtxCreate(&other, 0, dev));
    ASSERT(LAUNCH(args) == KUDA_ERROR_INVALID_CONTEXT);
    OK(kuCtxDestroy(other));
    OK(kuCtxSetCurrent(ctx));
    ASSERT(LAUNCH(NULL) == KUDA_ERROR_INVALID_VALUE);
    args[1] = NULL;
    ASSERT(LAUNCH(args) == KUDA_ERROR_INVALID_VALUE);
    args[1] = &y;
    ASSERT(kuLaunchKernel(fn, 1, 1, 1, 0, 1, 1, 0, NULL, args, NULL) == KUDA_ERROR_INVALID_VALUE);

    /* A third word is outside all three 8-byte BOs. The next fence still runs. */
    n = 3;
    ASSERT(LAUNCH(args) == KUDA_ERROR_LAUNCH_FAILED);
    n = 2;
    OK(LAUNCH(args));
    OK(kuCtxSynchronize());
    OK(kuMemcpyDtoH(out, z, sizeof out));
    ASSERT(out[0] == 6 && out[1] == 8);
    OK(kuMemFree(x));
    ASSERT(kuMemFree(x) == KUDA_ERROR_INVALID_VALUE);
    ASSERT(LAUNCH(args) == KUDA_ERROR_INVALID_VALUE);
    OK(kuModuleUnload(mod));
    ASSERT(LAUNCH(args) == KUDA_ERROR_INVALID_HANDLE);

    /* Same name and parameters, different native program. Use packed args. */
    unsigned char data[8192];
    FILE *file = fopen("changed.v3d", "rb");
    ASSERT(file && fread(data, 1, sizeof data, file) > 32 && feof(file));
    fclose(file);
    data[0] ^= 1;
    ASSERT(kuModuleLoadData(&mod, data) == KUDA_ERROR_INVALID_IMAGE);
    data[0] ^= 1;
    OK(kuModuleLoadData(&mod, data));
    memset(data, 0, sizeof data);
    OK(kuModuleGetFunction(&fn, mod, "pair_add"));
    struct { CUdeviceptr left, right, dst; int count; } packed = {y, y, z, 2};
    size_t bytes = 28;
    void *extra[] = {KU_LAUNCH_PARAM_BUFFER_POINTER, &packed,
                     KU_LAUNCH_PARAM_BUFFER_SIZE, &bytes, KU_LAUNCH_PARAM_END};
    OK(kuLaunchKernel(fn, 1, 1, 1, 128, 1, 1, 0, NULL, NULL, extra));
    OK(kuMemcpyDtoH(out, z, sizeof out));
    ASSERT(out[0] == 9 && out[1] == 25);
    /* Destroy with a live module, program and two live buffers. */
    OK(kuCtxDestroy(ctx));
    ASSERT(kuCtxSynchronize() == KUDA_ERROR_INVALID_CONTEXT);
    return 0;
}
