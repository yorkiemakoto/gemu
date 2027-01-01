#include "internal.hpp"
#include "../error.hpp"
#include "../interpreter.hpp"
#include "../v3d/execute.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <ostream>

namespace gemu::compute {
namespace {

using detail::reject;
constexpr BackendInfo devices[] = {
    {Backend::v1, "v1", "v1-le64", 16, 64, false, false},
    {Backend::v3d, "v3d", "kfat/kvd7", 16, 32, true, false},
    {Backend::ptx, "ptx", "ptx-text", 32, 64, true, true},
    {Backend::gfx900, "gfx900", "amdhsa-elf", 64, 64, true, true},
    {Backend::gfx1030, "gfx1030", "amdhsa-elf", 32, 64, true, true},
};

void run_v1(detail::Machine &m) {
    const auto &j = m.job;
    if (j.image.size() % 8 || j.image.size() / 8 > GPUEMU_V1_MAX_WORDS ||
        j.args.size() != 3 || (j.local_size && j.local_size != GPUEMU_V1_WIDTH))
        reject("V1 requires LE64 words, three slots and SIMD16");
    std::vector<uint64_t> code(j.image.size() / 8);
    std::memcpy(code.data(), j.image.data(), j.image.size());
    gpuemu_launch job{code.data(), code.size(), j.invocations, {}, j.max_steps};
    std::copy(j.args.begin(), j.args.end(), job.buffers);
    gpuemu_stats stats{};
    gpuemu::V1Observation obs{j.trace};
    gpuemu::execute(m.memory, gpuemu::v1::decode(code), job, stats, &obs);
    m.result = {j.target, stats.groups, stats.groups, GPUEMU_V1_WIDTH, stats.steps,
                obs.loads, obs.stores};
}

void run_v3d(detail::Machine &m) {
    const auto &j = m.job;
    std::vector<uint32_t> words;
    for (auto arg : j.args) {
        if (arg > UINT32_MAX) reject("V3D arguments are 32-bit words");
        words.push_back(uint32_t(arg));
    }
    auto p = v3d::bind(j.image, j.entry, words, j.invocations);
    if (j.local_size && j.local_size != p.local_size) reject("V3D local size mismatch");
    auto count = [](void *dst, const gemu_event *e) {
        auto &result = *static_cast<Result *>(dst);
        if (e->kind == GEMU_LOAD || e->kind == GEMU_ATOMIC_OLD) ++result.loads;
        if (e->kind == GEMU_STORE) ++result.stores;
    };
    v3d::Result stats;
    v3d::execute(p, m.memory, j.max_steps, stats, {count, &m.result}, j.trace);
    m.result.groups = p.groups * p.groups_y * p.groups_z;
    m.result.waves = stats.waves;
    m.result.steps = stats.steps;
    m.result.local_size = p.local_size;
}

} // namespace

std::span<const BackendInfo> backends() noexcept { return devices; }

const BackendInfo &backend(Backend id) {
    for (const auto &b : devices) if (b.id == id) return b;
    reject("unknown compute backend");
}

const BackendInfo &backend(std::string_view name) {
    for (const auto &b : devices) if (b.name == name) return b;
    reject("unknown compute backend: " + std::string(name));
}

Result run(const Dispatch &request, std::span<const Buffer> buffers) {
    auto j = request;
    const auto &b = backend(j.target);
    if (!j.invocations || !j.max_steps || j.image.empty() || j.image.size() > (64u << 20) ||
        j.entry.size() > 255 || j.entry.find('\0') != j.entry.npos || j.args.size() > 256 ||
        j.entry.empty() == b.entry_required)
        reject("invalid compute image, entry, arguments, invocation count or budget");
    if (const auto *c = j.costs) {
        if (!b.model_available || !c->issue || !std::has_single_bit(c->sector_bytes) ||
            c->sector_bytes < 4 || c->sector_bytes > 4096)
            reject("invalid or unsupported compute cost model");
    }
    // Snapshot launch state even if a caller maps its storage into the job.
    const std::vector<uint64_t> args(j.args.begin(), j.args.end());
    j.args = args;
    const auto costs = j.costs ? *j.costs : Costs{};
    if (j.costs) j.costs = &costs;
    Result r{j.target};
    gpuemu::AddressSpace memory(256ull << 20);
    try {
        for (const auto &buf : buffers) {
            if ((buf.address & 3) || unsigned(buf.access) < 1 || unsigned(buf.access) > 3 ||
                (b.address_bits == 32 && (buf.address > UINT32_MAX ||
                 buf.words.size() > ((1ull << 32) - buf.address) / 4)))
                reject("invalid buffer address, size or permissions");
            memory.map(buf.address, buf.words.data(), buf.words.size_bytes(), unsigned(buf.access));
        }
        detail::Machine machine{j, memory, r};
        switch (j.target) {
        case Backend::v1: run_v1(machine); break;
        case Backend::v3d: run_v3d(machine); break;
        case Backend::ptx: detail::ptx(machine); break;
        case Backend::gfx900:
        case Backend::gfx1030: detail::amdgpu(machine); break;
        default: reject("missing compute implementation");
        }
    } catch (const gpuemu::Fault &f) {
        reject(std::string(b.name) + ": " + f.message);
    }
    return r;
}

namespace detail {

void Machine::shape(uint32_t local) {
    if (!local || local > 1024 || (job.local_size && job.local_size != local))
        reject("invalid or incompatible local size");
    result.local_size = local;
    result.groups = (job.invocations - 1) / local + 1;
    if (uint64_t(result.groups) * local > UINT32_MAX) reject("padded grid overflow");
}

static void charge(Result &r, uint64_t cycles) {
    if (cycles > UINT64_MAX - r.model_cycles) reject("compute cost overflow");
    r.model_cycles += cycles;
}

void Machine::issue(uint32_t at, uint64_t mask, std::string_view opcode, Kind kind) {
    pc = at;
    if (result.steps == job.max_steps) fault(UINT32_MAX, "step limit reached");
    ++result.steps;
    if (kind == Kind::branch) ++result.branches;
    const bool load = kind == Kind::scalar_load || (mask && kind == Kind::load);
    if (load) ++result.load_packets;
    if (mask && kind == Kind::store) ++result.store_packets;
    if (job.trace)
        *job.trace << "group=" << group << " wave=" << wave << " pc=" << pc
                   << " op=" << opcode << " mask=0x" << std::hex << mask << std::dec << '\n';
    if (auto *c = job.costs) {
        used = 0;
        charge(result, c->issue);
        if (kind == Kind::branch) charge(result, c->branch);
        if (load) charge(result, c->load);
        if (mask && kind == Kind::store) charge(result, c->store);
    }
}

void Machine::access(uint32_t lane, uint64_t address, uint32_t value, bool write) {
    ++(write ? result.stores : result.loads);
    if (job.trace) {
        *job.trace << "group=" << group << " wave=" << wave << " pc=" << pc;
        if (lane == UINT32_MAX) *job.trace << " scope=scalar";
        else *job.trace << " lane=" << lane;
        *job.trace << (write ? " store" : " load") << " address=0x" << std::hex << address
                   << " value=0x" << value << std::dec << '\n';
    }
    if (auto *c = job.costs) {
        const auto tag = address / c->sector_bytes;
        if (std::find(sectors.begin(), sectors.begin() + used, tag) == sectors.begin() + used) {
            if (used == sectors.size()) reject("too many memory accesses in a wave");
            sectors[used++] = tag;
            ++result.sectors;
            charge(result, c->sector);
        }
    }
}

uint32_t Machine::load(uint32_t lane, uint64_t address) {
    try {
        auto value = memory.load(address, 0);
        access(lane, address, value, false);
        return value;
    } catch (const gpuemu::Fault &f) { fault(lane, f.message); }
}

void Machine::store(uint32_t lane, uint64_t address, uint32_t value) {
    try {
        memory.store(address, 0, value);
        access(lane, address, value, true);
    } catch (const gpuemu::Fault &f) { fault(lane, f.message); }
}

void Machine::fault(uint32_t lane, const std::string &why) const {
    reject(std::string(backend(job.target).name) + " group=" + std::to_string(group) +
           " wave=" + std::to_string(wave) + " pc=" + std::to_string(pc) +
           (lane == UINT32_MAX ? "" : " lane=" + std::to_string(lane)) + ": " + why);
}

} // namespace detail
} // namespace gemu::compute
