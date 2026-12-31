// In-process implementation of the SHM CL subset used by the raspi5 BSP.
// The BSP owns CUdeviceptr ranges, packing, program residency and synchronization.
// This boundary receives only GPD3 bytes and a g2d_cl_dispatch_req_t.
#include "v3d/image.hpp"
#include "request.h"
#include <gemu/profile.hpp>
#include <g2dclient/g2dclient.h>
#include <kuda.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>

namespace {
using namespace gemu::v3d;
using Bytes = std::vector<uint8_t>;
using Context = std::unique_ptr<gemu_v3d_context, decltype(&gemu_v3d_destroy)>;

// Like upstream KUDA these registries require serialized calls.
std::map<CUcontext, Context> contexts;
std::map<int, std::vector<uint32_t>> segments;
std::map<int, Bytes> programs;
int next_id = 1;

void require(bool ok, const char *reason) {
    if (!ok) throw std::runtime_error(reason);
}
void check(gemu_status status) {
    if (status != GEMU_OK) throw std::runtime_error(gemu_last_error());
}

template<class Fn> int transport(Fn fn) {
    try {
        return fn();
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GEMU G2D: %s\n", e.what());
        return G2D_ERR_FAILED;
    }
}

std::span<uint32_t> segment(const g2d_canvas_t &c) {
    auto &words = segments.at(c.shm_id);
    require((c.dma == 0 || c.dma == 2) && (c.dma || !c.addr) &&
            c.phy == uintptr_t(words.data()) && c.size && c.size <= words.size() * 4 &&
            c.h == 1 && c.w && !(c.addr % 4) && c.addr <= c.size &&
            c.w <= (c.size - c.addr) / 4, "invalid SHM canvas");
    return words;
}

// Keep a single backing BO per SHM id, including repeated and interior
// bindings. The synchronous BSP may read or write SHM between any two jobs.
struct Submission {
    gemu_v3d_context *ctx;
    struct Mapping {
        gemu_bo handle;
        uint32_t address;
        std::span<uint32_t> words;
    };
    std::map<int, Mapping> mapped;
    uint32_t next = 0x40000000;
    gemu_fence fence = 0;
    Profiler *profiler = nullptr;

    explicit Submission(gemu_v3d_context *device) : ctx(device) {}
    ~Submission() {
        if (profiler) profiler->cancel();
        if (fence) gemu_fence_free(ctx, fence);
        for (const auto &[id, bo] : mapped)
            if (bo.handle) gemu_bo_free(ctx, bo.handle);
    }

    uint32_t upload(int id, const void *data, size_t bytes, unsigned flags) {
        auto &bo = mapped[id];
        if (bo.handle) return bo.address;
        bo.address = next;
        check(gemu_bo_alloc(ctx, next, std::max(size_t{4}, bytes), flags, &bo.handle));
        next += (uint32_t(bytes) + 8191u) & ~4095u;
        void *dst;
        check(gemu_bo_map(ctx, bo.handle, &dst));
        if (bytes) std::memcpy(dst, data, bytes);
        check(gemu_bo_unmap(ctx, bo.handle));
        return bo.address;
    }

    void execute(const g2d_cl_dispatch_req_t &req) {
        require(req.num_args <= 4 && req.num_uniforms <= G2D_CL_BATCH_UNIFORMS,
                "unsupported CL argument count");
        std::span<const uint32_t> params;
        if (req.num_uniforms) {
            require(!req.unif.dma && req.unif.w == req.num_uniforms, "invalid CL uniforms");
            params = segment(req.unif).first(req.num_uniforms);
        }
        std::vector<uint32_t> bindings;
        for (unsigned i = 0; i < req.num_args; ++i) {
            const auto &c = req.args[i];
            auto words = segment(c);
            auto address = upload(c.shm_id, words.data(), words.size_bytes(), GEMU_READ | GEMU_WRITE);
            mapped.at(c.shm_id).words = words;
            bindings.push_back(address + uint32_t(c.addr));
        }
        const auto &g = req.wg_count;
        if (std::getenv("GEMU_KUDA_REQUESTS")) {
            uint32_t hashes[4]{};
            for (unsigned i = 0; i < req.num_args; ++i) {
                const auto &a = req.args[i];
                if (a.shm_id != req.unif.shm_id)
                    hashes[i] = request_hash(segment(a).data(), a.size);
            }
            print_request(&req, params.data(), hashes);
        }
        auto stage = bind_gpd3(programs.at(req.prog_handle), params, bindings,
                               {g[0], g[1], g[2]}, req.wg_size);
        const auto &p = stage.program;
        auto code = upload(-1, p.code.data(), p.code.size() * 8, GEMU_EXEC);
        auto unif = upload(-2, p.uniforms.data(), p.uniforms.size() * 4, GEMU_READ);
        auto job = make_csd(stage, code, unif);
        if (auto path = std::getenv("GEMU_KUDA_PROFILE")) {
            // The serialized BSP sees handles, not module entry names.
            static Profiler stream(path, nullptr);
            profiler = &stream;
            job = profiler->begin(job, "handle=" + std::to_string(req.prog_handle));
        }
        check(gemu_submit_csd(ctx, &job, &fence));
        auto status = gemu_fence_wait(ctx, fence);
        gemu_fence_info info;
        check(gemu_fence_query(ctx, fence, &info));
        // Preserve earlier stores even when a later instruction faults.
        for (const auto &[id, bo] : mapped) {
            if (bo.words.empty()) continue;
            void *src;
            check(gemu_bo_map(ctx, bo.handle, &src));
            std::memcpy(bo.words.data(), src, bo.words.size_bytes());
            check(gemu_bo_unmap(ctx, bo.handle));
        }
        require(status == GEMU_OK && info.state == GEMU_COMPLETE, info.error);
        if (profiler) profiler->finish();
        profiler = nullptr;
        if (std::getenv("GEMU_KUDA_TRACE"))
            std::fprintf(stderr, "GEMU CL_DISPATCH=0 handle=%d groups=%u,%u,%u local=%u "
                         "fence=complete waves=%u steps=%llu\n", req.prog_handle, g[0], g[1],
                         g[2], req.wg_size, info.waves, static_cast<unsigned long long>(info.steps));
    }
};
} // namespace

extern "C" {
CUresult gemu_kuda_open(CUcontext ctx) {
    gemu_v3d_context *raw = nullptr;
    if (gemu_v3d_create(gemu_v3d_device(), &raw) != GEMU_OK) return KUDA_ERROR_OUT_OF_MEMORY;
    Context owned(raw, gemu_v3d_destroy);
    try {
        contexts.emplace(ctx, std::move(owned));
        return KUDA_SUCCESS;
    } catch (const std::bad_alloc &) {
        return KUDA_ERROR_OUT_OF_MEMORY;
    }
}

void gemu_kuda_close(CUcontext ctx) { contexts.erase(ctx); }

int g2d_get_version(uint32_t *version) {
    *version = 71;
    return G2D_OK;
}
int g2d_get_clock(uint32_t *) { return G2D_ERR_NOT_SUPPORTED; }

int g2d_shm_alloc_phy(uint32_t bytes, int *id, uint32_t **pixels, ewokos_addr_t *phy) {
    return transport([&] {
        require(bytes && bytes <= gemu_v3d_device()->memory_bytes && next_id < INT32_MAX,
                "invalid SHM allocation");
        *id = next_id++;
        auto &words = segments.try_emplace(*id, (bytes + 3u) / 4).first->second;
        *pixels = words.data();
        if (std::getenv("GEMU_KUDA_REQUESTS"))
            std::printf("segment=%d bytes=%u\n", *id, bytes);
        // Host-only identity token. Never passed to a QPU as an address.
        *phy = uintptr_t(*pixels);
        return G2D_OK;
    });
}

void g2d_shm_free(uint32_t *pixels) {
    auto it = std::find_if(segments.begin(), segments.end(),
                           [pixels](const auto &pair) { return pair.second.data() == pixels; });
    if (it != segments.end()) segments.erase(it);
}

int g2d_cl_program(const g2d_cl_program_req_t *req) {
    return transport([&] {
        const auto &c = req->blob;
        auto data = reinterpret_cast<const uint8_t *>(segment(c).data());
        require(!c.dma && c.w * 4 == c.size && next_id < INT32_MAX, "invalid GPD3 upload");
        int handle = next_id++;
        programs.try_emplace(handle, data, data + c.size);
        if (std::getenv("GEMU_KUDA_TRACE")) {
            uint32_t hash = 2166136261u;
            for (uint8_t byte : programs.at(handle)) hash = (hash ^ byte) * 16777619u;
            std::fprintf(stderr, "GEMU CL_PROGRAM handle=%d bytes=%u fnv=%08x\n",
                         handle, c.size, hash);
        }
        return handle;
    });
}

int g2d_cl_program_free(const g2d_cl_program_free_req_t *req) {
    return programs.erase(req->prog_handle) ? G2D_OK : G2D_ERR_FAILED;
}

int g2d_cl_dispatch(const g2d_cl_dispatch_req_t *req) {
    return transport([&] {
        CUcontext current = nullptr;
        require(kuCtxGetCurrent(&current) == KUDA_SUCCESS && current, "no KUDA context");
        Submission(contexts.at(current).get()).execute(*req);
        return G2D_OK;
    });
}
} // extern "C"
