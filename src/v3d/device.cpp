#include <gemu/device.h>
#include "execute.hpp"
#include "timing.hpp"
#include "../call.hpp"

#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <stdexcept>

namespace {
using namespace gpuemu;
constexpr gemu_device device{"V3D 7.1", 16, 256ull << 20, 10'000'000};
std::atomic<uint64_t> next_id{1};

void require(bool ok, const char *reason) {
    if (!ok) fail(GEMU_INVALID_ARGUMENT, "%s", reason);
}

struct Buffer {
    size_t &used;
    unsigned access;
    std::vector<uint32_t> words;
    bool mapped = false;

    Buffer(size_t &total, size_t bytes, unsigned flags)
        : used(total), access(flags), words(bytes / 4) { used += bytes; }
    ~Buffer() { used -= words.size() * 4; }
};

using Mappings = std::map<uint32_t, std::shared_ptr<Buffer>>;

struct Job {
    gemu_fence fence;
    gemu_csd csd;
    gemu_csd_options options;
    Mappings mappings;
};

template<class T>
T &find_handle(std::map<uint64_t, T> &handles, uint64_t id) {
    auto it = handles.find(id);
    require(it != handles.end(), "invalid or released handle");
    return it->second;
}

} // namespace

namespace gpuemu::v3d {
// Only one workgroup per supergroup. EwokOS CL uses this for aligned sizes.
// CFG4 is the batch count on Pi 5 (IP revision >= 6).
Program decode_csd(const uint32_t cfg[8]) {
    Program p;
    p.groups = cfg[0] >> 16;
    p.groups_y = cfg[1] >> 16;
    p.groups_z = cfg[2] >> 16;
    const uint64_t total = uint64_t(p.groups) * p.groups_y * p.groups_z;
    p.local_size = cfg[3] & 255;
    if (!p.local_size) p.local_size = 256;
    const auto batches = (p.local_size + 15) / 16;
    const auto max_sg = (cfg[3] >> 20) & 63;
    require(total && !((cfg[0] | cfg[1] | cfg[2]) & 65535),
            "expected nonempty CSD without workgroup offsets");
    require(!(cfg[3] >> 26) && (!max_sg || max_sg + 1 == total) &&
            ((cfg[3] >> 8) & 15) == 1 &&
            ((cfg[3] >> 12) & 255) + 1 == batches && cfg[4] == total * batches,
            "unsupported CSD supergroup or inconsistent batch count");
    require((cfg[5] & 4) && !cfg[7] && cfg[6] && !(cfg[6] % 4),
            "unsupported CSD flags or uniform address");
    // Threading (bit 0) affects scheduling, not instruction semantics.
    p.single_segment = cfg[5] & 2;
    return p;
}
} // namespace gpuemu::v3d

namespace {
v3d::Program bind_csd(const gemu_csd &csd, const Mappings &bindings) {
    const auto *cfg = csd.cfg;
    auto p = v3d::decode_csd(cfg);
    require(csd.code_bytes && csd.code_bytes <= 65536 * 8 && !(csd.code_bytes % 8) &&
            csd.uniform_bytes <= 16384 * 4 && !(csd.uniform_bytes % 4),
            "invalid code or uniform length");
    auto copy = [&](uint32_t va, unsigned access, void *dst, uint32_t bytes) {
        auto it = bindings.upper_bound(va);
        if (it == bindings.begin()) fail(GEMU_MEMORY_FAULT, "unmapped CSD address 0x%x", va);
        const auto &[base, bo] = *--it;
        if (!(bo->access & access) || uint64_t(va - base) + bytes > bo->words.size() * 4)
            fail(GEMU_MEMORY_FAULT, "CSD permission or bounds fault at 0x%x", va);
        if (bytes) std::memcpy(dst, bo->words.data() + (va - base) / 4, bytes);
    };
    p.code.resize(csd.code_bytes / 8);
    p.uniforms.resize(csd.uniform_bytes / 4);
    copy(cfg[5] & ~7u, GEMU_EXEC, p.code.data(), csd.code_bytes);
    copy(cfg[6], GEMU_READ, p.uniforms.data(), csd.uniform_bytes);
    return p;
}

void run_job(const Job &job, gemu_fence_info &info, v3d::Timeline *model) {
    v3d::Result result;
    info.status = call([&] {
        auto program = bind_csd(job.csd, job.mappings);
        program.shared_base = job.options.shared_base;
        program.shared_bytes = job.options.shared_bytes;
        program.reverse = job.options.reverse != 0;
        AddressSpace space(device.memory_bytes);
        for (const auto &[base, bo] : job.mappings)
            space.map(base, bo->words.data(), bo->words.size() * 4, bo->access);
        const auto limit = job.csd.max_steps ? job.csd.max_steps : device.default_max_steps;
        try {
            v3d::execute(program, space, limit, result, {job.csd.observe, job.csd.user}, nullptr, model);
        } catch (const std::runtime_error &e) {
            fail(GEMU_INVALID_INSTRUCTION, "%s", e.what());
        }
    });
    info.steps = result.steps;
    info.waves = result.waves;
    info.state = info.status == GEMU_OK ? GEMU_COMPLETE : GEMU_FAILED;
    if (info.status != GEMU_OK) std::snprintf(info.error, sizeof info.error, "%s", last_error);
}
} // namespace

struct gemu_v3d_context {
    size_t used = 0; // includes freed mappings retained by queued jobs
    Mappings mappings;
    std::map<gemu_bo, uint32_t> addresses;
    std::map<gemu_fence, gemu_fence_info> fences;
    std::deque<Job> queue;
    v3d::Timeline *model = nullptr;
};

void gpuemu::v3d::attach_timeline(gemu_v3d_context *ctx, Timeline *model) { ctx->model = model; }

extern "C" {

const gemu_device *gemu_v3d_device(void) { return &device; }

gemu_status gemu_v3d_create(const gemu_device *dev, gemu_v3d_context **out) {
    return gpuemu::call([&] {
        require(dev == &device && out, "invalid V3D device or output");
        *out = new gemu_v3d_context;
    });
}

void gemu_v3d_destroy(gemu_v3d_context *ctx) { delete ctx; }

gemu_status gemu_bo_alloc(gemu_v3d_context *ctx, uint32_t base, size_t bytes,
                          unsigned access, gemu_bo *out) {
    return gpuemu::call([&] {
        require(ctx && out && base && !(base % 4) && bytes && !(bytes % 4) &&
                bytes <= (1ull << 32) - base && access && !(access & ~7u),
                "invalid BO address, size or permissions");
        if (bytes > device.memory_bytes - ctx->used)
            gpuemu::fail(GEMU_OUT_OF_MEMORY, "BO budget exceeded");
        auto &m = ctx->mappings;
        auto next = m.lower_bound(base);
        require(next == m.end() || bytes <= next->first - base, "overlapping BO");
        if (next != m.begin()) {
            auto prev = std::prev(next);
            require(prev->second->words.size() * 4 <= base - prev->first, "overlapping BO");
        }
        auto bo = std::make_shared<Buffer>(ctx->used, bytes, access);
        const auto id = next_id++;
        ctx->addresses.emplace(id, base);
        try {
            m.emplace_hint(next, base, std::move(bo));
        } catch (...) {
            ctx->addresses.erase(id);
            throw;
        }
        *out = id;
    });
}

gemu_status gemu_bo_map(gemu_v3d_context *ctx, gemu_bo id, void **out) {
    return gpuemu::call([&] {
        require(ctx && out, "invalid context or mapping output");
        auto &bo = ctx->mappings.at(find_handle(ctx->addresses, id));
        require(!bo->mapped && bo.use_count() == 1, "BO mapped or pending");
        bo->mapped = true;
        *out = bo->words.data();
    });
}

gemu_status gemu_bo_unmap(gemu_v3d_context *ctx, gemu_bo id) {
    return gpuemu::call([&] {
        require(ctx, "null context");
        auto &bo = ctx->mappings.at(find_handle(ctx->addresses, id));
        require(bo->mapped, "BO not mapped");
        bo->mapped = false;
    });
}

gemu_status gemu_bo_free(gemu_v3d_context *ctx, gemu_bo id) {
    return gpuemu::call([&] {
        require(ctx, "null context");
        auto base = find_handle(ctx->addresses, id);
        require(!ctx->mappings.at(base)->mapped, "unmap BO before free");
        ctx->mappings.erase(base);
        ctx->addresses.erase(id);
    });
}

gemu_status gemu_submit_csd(gemu_v3d_context *ctx, const gemu_csd *job, gemu_fence *out) {
    return gemu_submit_csd_ex(ctx, job, nullptr, out);
}

gemu_status gemu_submit_csd_ex(gemu_v3d_context *ctx, const gemu_csd *job,
                               const gemu_csd_options *options, gemu_fence *out) {
    return gpuemu::call([&] {
        require(ctx && job && out, "invalid submission");
        const auto settings = options ? *options : gemu_csd_options{};
        require(settings.reverse <= 1, "invalid schedule");
        for (const auto &[base, bo] : ctx->mappings)
            require(!bo->mapped, "unmap BO before submit");
        const auto id = next_id++;
        ctx->fences.emplace(id, gemu_fence_info{});
        try {
            ctx->queue.push_back({id, *job, settings, ctx->mappings});
        } catch (...) {
            ctx->fences.erase(id);
            throw;
        }
        *out = id;
    });
}

gemu_status gemu_fence_query(gemu_v3d_context *ctx, gemu_fence id, gemu_fence_info *out) {
    return gpuemu::call([&] {
        require(ctx && out, "invalid fence query");
        *out = find_handle(ctx->fences, id);
    });
}

gemu_status gemu_fence_wait(gemu_v3d_context *ctx, gemu_fence id) {
    return gpuemu::call([&] {
        require(ctx, "null context");
        auto &target = find_handle(ctx->fences, id);
        while (target.state == GEMU_PENDING) {
            const auto &job = ctx->queue.front();
            run_job(job, ctx->fences.at(job.fence), ctx->model);
            ctx->queue.pop_front();
        }
        if (target.status != GEMU_OK) gpuemu::fail(target.status, "%s", target.error);
    });
}

gemu_status gemu_fence_free(gemu_v3d_context *ctx, gemu_fence id) {
    return gpuemu::call([&] {
        require(ctx, "null context");
        require(find_handle(ctx->fences, id).state != GEMU_PENDING, "pending fence");
        ctx->fences.erase(id);
    });
}
} // extern "C"
