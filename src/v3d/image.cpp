#include "decode.hpp"
#include "image.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>

namespace gpuemu::v3d {
namespace {

// Lookups are relative to a bounded view of the current container, never a cast
// to a host ABI struct. GPD3 has a 684-byte header, so code can be unaligned.
struct View {
    std::span<const uint8_t> bytes;

    View slice(size_t start, size_t length) const {
        if (start > bytes.size() || length > bytes.size() - start)
            reject("truncated or out-of-range image section");
        return {bytes.subspan(start, length)};
    }
    uint32_t u16(size_t pos) const {
        auto b = slice(pos, 2).bytes;
        return uint32_t(b[0]) | uint32_t(b[1]) << 8;
    }
    uint32_t u32(size_t pos) const { return u16(pos) | u16(pos + 2) << 16; }
};

View payload(View file) {
    if (file.u32(0) != 0x5441464b) return file; // KFAT
    if (file.u16(4) != 1 || file.u32(8) != file.bytes.size()) reject("invalid KFAT header");
    const auto n = file.u16(6);
    size_t end = 12 + n * 24;
    std::optional<View> target;
    for (size_t i = 0; i < n; ++i) {
        auto e = file.slice(12 + i * 24, 24);
        const auto offset = e.u32(8), size = e.u32(12);
        if (offset < end || offset % 8 || !size || e.u32(16) || e.u32(20))
            reject("invalid KFAT offset, flags or length");
        const auto sub = file.slice(offset, size);
        if (e.u32(0) == 71) {
            if (e.u32(4) != 4 || target) reject("wrong kind or duplicate V3D entry in KFAT");
            target = sub;
        }
        end = size_t(offset) + size;
    }
    if (!target) reject("KFAT has no arch=71 entry");
    return *target;
}

unsigned validate_blob(View b) {
    if (b.bytes.size() < 684 || b.u32(0) != 0x33445047 || b.u32(4) != 6 ||
        b.u32(8) || b.u32(12) || b.u32(16) || b.u32(20) ||
        b.u32(584) || b.u32(588) || b.u32(644) || b.bytes[638] ||
        b.u32(628) || b.bytes[637] > 1)
        reject("invalid GPD3 compute header");
    const uint64_t w = b.u32(608), u = b.u32(612);
    if (!w || w % 2 || w > 131072 || u > 16384 ||
        b.u32(24) != 4 * (w + 2 * u) || b.bytes.size() - 684 != b.u32(24))
        reject("invalid GPD3 code or uniform size");
    unsigned local = 1;
    for (unsigned axis = 0; axis < 3; ++axis) {
        auto dim = b.u32(616 + axis * 4);
        if (!dim || dim > 256 / local)
            reject("invalid workgroup dimensions");
        local *= dim;
    }
    return local;
}

struct Kernel {
    View record, blob;

    size_t scalars() const { return record.bytes.size() - 130; }

    void validate() const {
        const auto &r = record;
        const auto &b = blob;
        const auto params = r.u16(160), pointers = r.u16(166), count = r.u16(168);
        const auto words = r.u32(156);
        if (!params || params > 32 || pointers > scalars() - 446 || count > params ||
            words > 64 || r.u32(148) || r.u16(172) > 1 || r.u16(176) > 1)
            reject("invalid parameter, shared memory or uniform metadata");
        uint32_t prev = 0;
        for (unsigned i = 0; i < params; ++i) {
            const unsigned pos = 190 + 8 * i;
            const auto off = r.u16(pos + 2), width = r.u16(pos + 4);
            if (r.u16(pos) != i || (width != 4 && width != 8) || off < prev ||
                off % width || off + width > r.u16(164) || r.u16(pos + 6) > 1)
                reject("invalid kernel parameter layout");
            prev = off + width;
        }
        std::set<uint32_t> seen, used;
        auto argument = [&](uint32_t ordinal, uint32_t width) {
            if (ordinal >= params || r.u16(194 + 8 * ordinal) != width || !seen.insert(ordinal).second)
                reject("bad pointer or scalar ordinal");
        };
        auto uniform = [&](uint32_t index) {
            if (index >= words || !used.insert(index).second) reject("bad uniform index");
        };
        for (unsigned j = 0; j < pointers; ++j) argument(r.bytes[446 + j], 8);
        for (unsigned j = 0; j < count; ++j) {
            const auto pos = scalars() + j * 4;
            argument(r.u16(pos), 4);
            uniform(r.u16(pos + 2));
        }
        if (r.u16(172)) uniform(r.u16(170));
        for (unsigned pos = 178; pos <= 188; pos += 2)
            if (r.u16(pos) != 0xffff) uniform(r.u16(pos));

        validate_blob(b);
        if (b.u32(632) != r.u32(152)) reject("inconsistent spill size");
        for (unsigned axis = 0; axis < 3; ++axis)
            if (b.u32(616 + axis * 4) != r.u32(136 + axis * 4))
                reject("invalid workgroup dimensions");
    }
};

std::vector<uint64_t> code(View blob) {
    std::vector<uint64_t> result(blob.u32(608) / 2);
    std::memcpy(result.data(), blob.bytes.data() + 684, result.size() * 8);
    return result;
}

std::optional<Kernel> scan(View data, std::string_view entry, size_t stride) {
    const auto n = data.u32(16);
    size_t end = 32 + stride * n;
    std::set<std::string_view> names;
    std::optional<Kernel> selected;
    for (size_t i = 0; i < n; ++i) {
        View r = data.slice(32 + stride * i, stride);
        if (r.bytes[127] || !r.bytes[0]) reject("invalid kernel name");
        std::string_view name(reinterpret_cast<const char *>(r.bytes.data()));
        if (!names.insert(name).second) reject("duplicate kernel name");
        const size_t offset = r.u32(128), length = r.u32(132);
        if (offset != ((end + 7) & ~size_t{7})) reject("incorrect or overlapping blob offset");
        Kernel kernel{r, data.slice(offset, length)};
        kernel.validate();
        if (name == entry) selected = kernel;
        end = offset + length;
    }
    if (end != data.bytes.size()) reject("unexpected trailing image data");
    return selected;
}

Kernel select(View file, std::string_view entry) {
    const auto data = payload(file);
    if (data.u32(0) != 0x3744564b || data.u32(4) != 1 || data.u32(8) != 32 ||
        data.u32(12) != data.bytes.size() || !data.u32(16) || data.u32(16) > 128)
        reject("invalid KVD7 v1 header");
    // The SSBO table grew from 4 to 8 bytes without a version bump.
    unsigned valid = 0;
    std::optional<Kernel> selected;
    std::string errors;
    for (size_t stride : {584u, 580u}) {
        try {
            selected = scan(data, entry, stride);
            ++valid;
        } catch (const std::runtime_error &e) {
            errors += " [" + std::to_string(stride) + "] " + e.what();
        }
    }
    if (!valid) reject("invalid KVD7 records:" + errors);
    if (valid > 1) reject("ambiguous KVD7 record layout");
    if (!selected) reject("kernel not found: " + std::string(entry));
    return *selected;
}

void expand(Program &p, View b, std::span<const uint32_t> params,
            std::span<const uint32_t> ssbo) {
    const auto base = 684 + b.u32(608) * 4, n = b.u32(612);
    for (unsigned j = 0; j < n; ++j) {
        const auto type = b.u32(base + j * 4);
        const auto value = b.u32(base + (n + j) * 4);
        if (type == 0) p.uniforms.push_back(value);
        else if (type == 1 && value < params.size()) p.uniforms.push_back(params[value]);
        else if (type == 19 && value < ssbo.size()) p.uniforms.push_back(ssbo[value]);
        else reject("unsupported QUNIFORM or invalid binding at index=" + std::to_string(j) +
                    " type=" + std::to_string(type));
    }
}

} // namespace

std::vector<uint64_t> extract(std::span<const uint8_t> image, std::string_view entry) {
    return code(select({image}, entry).blob);
}

Program bind(std::span<const uint8_t> image, std::string_view entry,
             std::span<const uint32_t> args, uint32_t invocations) {
    return bind_nd(image, entry, args, {invocations, 1, 1});
}

Program bind_nd(std::span<const uint8_t> image, std::string_view entry,
                std::span<const uint32_t> args, Extent invocations) {
    const auto kernel = select({image}, entry);
    const auto [r, b] = kernel;
    if (args.size() != r.u16(160)) reject("argument count mismatch");
    if (r.u16(174) || r.u32(152)) reject("unsupported row reshaping or spills");

    Program p;
    p.code = code(b);
    Extent groups{};
    p.local_size = 1;
    for (unsigned axis = 0; axis < 3; ++axis) {
        if (!invocations[axis]) reject("invalid invocation count");
        const auto local = r.u32(136 + axis * 4);
        p.local_size *= local;
        groups[axis] = 1 + (invocations[axis] - 1) / local;
    }
    if (r.u16(176)) groups[0] = std::min(groups[0], 24u);
    if (std::any_of(groups.begin(), groups.end(), [](auto n) { return n > 65535; }) ||
        uint64_t(groups[0]) * groups[1] * groups[2] * ((p.local_size + 15) / 16) > UINT32_MAX)
        reject("invalid V3D dispatch shape");
    p.groups = groups[0];
    p.groups_y = groups[1];
    p.groups_z = groups[2];
    p.single_segment = b.bytes[637] != 0;

    std::vector<uint32_t> params(r.u32(156));
    uint32_t null_mask = 0;
    std::vector<uint32_t> ssbo;
    for (unsigned j = 0; j < r.u16(166); ++j) {
        const auto addr = args[r.bytes[446 + j]];
        if ((!addr && !r.u16(172)) || addr % 4) reject("null or unaligned SSBO argument");
        if (!addr) null_mask |= 1u << j;
        ssbo.push_back(addr);
    }
    if (r.u16(172)) params[r.u16(170)] = null_mask;
    for (unsigned j = 0; j < r.u16(168); ++j) {
        const auto pos = kernel.scalars() + j * 4;
        params[r.u16(pos + 2)] = args[r.u16(pos)];
    }
    for (unsigned axis = 0; axis < 3; ++axis) {
        const auto grid = r.u16(178 + axis * 2), block = r.u16(184 + axis * 2);
        if (grid != 0xffff) params[grid] = groups[axis];
        if (block != 0xffff) params[block] = r.u32(136 + axis * 4);
    }
    expand(p, b, params, ssbo);
    return p;
}

ComputeStage bind_cl(std::span<const uint8_t> image, std::string_view entry,
                     std::span<const uint32_t> params, std::span<const uint32_t> ssbo,
                     Extent groups, uint32_t local) {
    const auto kernel = select({image}, entry);
    const auto [r, b] = kernel;
    if (r.u32(156) != params.size() || r.u16(166) != ssbo.size())
        reject("G2D dispatch incompatible with compute stage");
    return bind_gpd3(b.bytes, params, ssbo, groups, local);
}

ComputeStage bind_gpd3(std::span<const uint8_t> blob, std::span<const uint32_t> params,
                       std::span<const uint32_t> ssbo, Extent groups, uint32_t local) {
    const View b{blob};
    if (validate_blob(b) != local || b.u32(632) || params.size() > 64 || ssbo.size() > 8 ||
        (b.bytes[636] != 1 && b.bytes[636] != 2 && b.bytes[636] != 4))
        reject("G2D dispatch incompatible with compute stage");
    Program p{code(b), {}, groups[0], local, b.bytes[637] != 0, groups[1], groups[2]};
    expand(p, b, params, ssbo);
    return {std::move(p), b.bytes[636] == 4};
}

gemu_csd make_csd(const ComputeStage &stage, uint32_t code, uint32_t uniforms) {
    const auto &p = stage.program;
    const auto local = p.local_size;
    if (!p.groups || p.groups > 65535 || !p.groups_y || p.groups_y > 65535 ||
        !p.groups_z || p.groups_z > 65535 || !local || local > 256 || local % 16 ||
        uint64_t(p.groups) * p.groups_y * p.groups_z * (local / 16) > UINT32_MAX)
        reject("unsupported CL dispatch geometry");
    gemu_csd csd{};
    csd.code_bytes = uint32_t(p.code.size() * 8);
    csd.uniform_bytes = uint32_t(p.uniforms.size() * 4);
    csd.cfg[0] = p.groups << 16;
    csd.cfg[1] = p.groups_y << 16;
    csd.cfg[2] = p.groups_z << 16;
    csd.cfg[3] = ((local / 16 - 1) << 12) | 0x100 | (local & 255);
    csd.cfg[4] = p.groups * p.groups_y * p.groups_z * (local / 16);
    csd.cfg[5] = code | 4u | (p.single_segment ? 2u : 0u) | unsigned(stage.four_threads);
    csd.cfg[6] = uniforms;
    return csd;
}

} // namespace gpuemu::v3d
