#include <gemu/trace.hpp>
#include "image.hpp"
#include "decode.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

namespace gpuemu::v3d {
namespace {

struct Reader {
    std::span<const uint8_t> rest;

    std::span<const uint8_t> take(size_t n) {
        if (n > rest.size()) reject("truncated gemutrace");
        auto chunk = rest.first(n);
        rest = rest.subspan(n);
        return chunk;
    }

    uint32_t word() {
        uint32_t value;
        std::memcpy(&value, take(4).data(), 4);
        return value;
    }

    std::vector<uint32_t> words(size_t bytes) {
        if (bytes % 4) reject("invalid gemutrace word span");
        auto chunk = take(bytes);
        std::vector<uint32_t> out(bytes / 4);
        if (bytes) std::memcpy(out.data(), chunk.data(), bytes);
        return out;
    }
};

bool overlaps(uint64_t start, uint64_t bytes, const TraceBuffer &bo) {
    return start < uint64_t(bo.original) + bo.before.size() * 4 && start + bytes > bo.original;
}

// Assign distinct, page-aligned VAs with a gap, avoiding every captured range.
// Thus an unpatched original pointer cannot accidentally name replay storage.
struct Allocator {
    const std::vector<TraceBuffer> &buffers;
    uint64_t next = 0x40000000;

    uint32_t reserve(size_t bytes) {
        for (;;) {
            auto it = std::find_if(buffers.begin(), buffers.end(),
                                   [&](const auto &bo) { return overlaps(next, bytes, bo); });
            if (it == buffers.end()) break;
            next = (it->original + it->before.size() * 4 + 4095) & ~uint64_t(4095);
        }
        if (next + bytes > (1ull << 32)) reject("relocated address overflow");
        const auto base = uint32_t(next);
        next = (next + bytes + 8191) & ~uint64_t(4095);
        return base;
    }

    uint32_t relocate(uint32_t pointer, uint32_t bytes) const {
        for (const auto &bo : buffers) {
            if (pointer < bo.original || pointer % 4 || !bytes) continue;
            const auto offset = pointer - bo.original;
            // The supported subrange canvas extends from offset through segment end.
            if (uint64_t(offset) + bytes == bo.before.size() * 4)
                return bo.address + offset;
        }
        reject("invalid SSBO relocation or canvas span");
    }
};

void check(gemu_status status) {
    if (status != GEMU_OK) reject(gemu_last_error());
}

} // namespace

Capture parse_trace(std::span<const uint8_t> bytes) {
    if (bytes.size() > (64u << 20)) reject("gemutrace exceeds 64 MiB");
    Reader r{bytes};
    if (std::memcmp(r.take(8).data(), "GEMUTRCE", 8) || r.word() != 1 || r.word() != 71)
        reject("invalid gemutrace magic, version or architecture");
    const auto source = r.word();
    if (source != 1 && source != 2) reject("unknown capture layer");
    const auto groups = r.word(), y = r.word(), z = r.word(), local = r.word();
    if (!groups || groups > 65535 || !y || y > 65535 || !z || z > 65535 ||
        !local || local % 16 || local > 256 || uint64_t(groups) * y * z * (local / 16) > UINT32_MAX)
        reject("unsupported gemutrace workgroup shape");
    const auto name_size = r.word(), image_size = r.word(), count = r.word();
    const auto bos = r.word(), bindings = r.word();
    if (!name_size || name_size > 127 || !image_size || count > 64 ||
        !bos || bos > 8 || !bindings || bindings > 8)
        reject("invalid gemutrace section counts");
    Capture capture{source == 1, {}, {}};
    auto &d = capture.dispatch;
    auto name = r.take(name_size);
    if (std::any_of(name.begin(), name.end(), [](auto c) { return c < 33 || c > 126; }))
        reject("invalid entry name");
    d.entry.assign(reinterpret_cast<const char *>(name.data()), name.size());
    auto image = r.take(image_size);
    auto params = r.words(count * 4);
    for (unsigned i = 0; i < bos; ++i) {
        const auto base = r.word(), size = r.word(), access = r.word();
        if (!base || base % 4 || !size || uint64_t(base) + size > (1ull << 32) ||
            !access || access > 3)
            reject("invalid gemutrace BO");
        for (const auto &bo : d.buffers)
            if (overlaps(base, size, bo)) reject("overlapping BOs: alias via the same BO");
        d.buffers.push_back({base, 0, access, r.words(size)});
    }
    Allocator allocator{d.buffers};
    for (auto &bo : d.buffers) bo.address = allocator.reserve(bo.before.size() * 4);
    std::vector<uint32_t> ssbo;
    for (unsigned i = 0; i < bindings; ++i) {
        const auto pointer = r.word(), size = r.word();
        ssbo.push_back(allocator.relocate(pointer, size));
    }
    // A replay failure and a capture failure are different events.
    const auto submit = r.word(), finish = r.word();
    if (submit || finish)
        reject("capture failed: dispatch=" + std::to_string(int32_t(submit)) +
               " finish=" + std::to_string(int32_t(finish)));
    auto stage = bind_cl(image, d.entry, params, ssbo, {groups, y, z}, local);
    d.code = std::move(stage.program.code);
    d.uniforms = std::move(stage.program.uniforms);
    auto &csd = d.csd;
    csd.code_bytes = uint32_t(d.code.size() * 8);
    csd.uniform_bytes = uint32_t(d.uniforms.size() * 4);
    csd.cfg[0] = groups << 16;
    csd.cfg[1] = y << 16;
    csd.cfg[2] = z << 16;
    csd.cfg[3] = ((local / 16 - 1) << 12) | 0x100 | (local & 255);
    csd.cfg[4] = groups * y * z * (local / 16);
    csd.cfg[5] = allocator.reserve(csd.code_bytes) | 4u |
                 (stage.program.single_segment ? 2u : 0u) | unsigned(stage.four_threads);
    csd.cfg[6] = allocator.reserve(std::max(4u, csd.uniform_bytes));

    // No post-dispatch byte is reachable from the Dispatch passed to replay().
    for (const auto &bo : d.buffers)
        if (bo.permissions & GEMU_WRITE)
            capture.expected.push_back(r.words(bo.before.size() * 4));
    if (capture.expected.empty() || !r.rest.empty()) reject("missing output or trailing gemutrace data");
    return capture;
}

Replay replay(const Dispatch &d) {
    if (d.code.size() != d.csd.code_bytes / 8 || d.uniforms.size() != d.csd.uniform_bytes / 4)
        reject("inconsistent replay code or uniform length");
    gemu_v3d_context *raw = nullptr;
    check(gemu_v3d_create(gemu_v3d_device(), &raw));
    std::unique_ptr<gemu_v3d_context, decltype(&gemu_v3d_destroy)> ctx(raw, gemu_v3d_destroy);
    auto upload = [&](uint32_t va, unsigned flags, const void *data, size_t size) {
        gemu_bo handle;
        check(gemu_bo_alloc(raw, va, std::max(size_t{4}, size), flags, &handle));
        void *p;
        check(gemu_bo_map(raw, handle, &p));
        if (size) std::memcpy(p, data, size);
        check(gemu_bo_unmap(raw, handle));
        return handle;
    };
    std::vector<gemu_bo> writable;
    Replay out{};
    for (const auto &bo : d.buffers) {
        auto id = upload(bo.address, bo.permissions, bo.before.data(), bo.before.size() * 4);
        if (bo.permissions & GEMU_WRITE) {
            writable.push_back(id);
            out.outputs.emplace_back(bo.before.size());
        }
    }
    upload(d.csd.cfg[5] & ~7u, GEMU_EXEC, d.code.data(), d.code.size() * 8);
    upload(d.csd.cfg[6], GEMU_READ, d.uniforms.data(), d.uniforms.size() * 4);
    gemu_fence fence;
    check(gemu_submit_csd_ex(raw, &d.csd, &d.options, &fence));
    check(gemu_fence_wait(raw, fence));
    check(gemu_fence_query(raw, fence, &out.fence));
    for (size_t i = 0; i < writable.size(); ++i) {
        void *p;
        check(gemu_bo_map(raw, writable[i], &p));
        std::memcpy(out.outputs[i].data(), p, out.outputs[i].size() * 4);
        check(gemu_bo_unmap(raw, writable[i]));
    }
    return out;
}

} // namespace gpuemu::v3d
