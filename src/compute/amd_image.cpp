#include "amd.hpp"

#include <algorithm>
#include <bit>
#include <map>

namespace gemu::compute::detail::amd {
namespace {

using Text = std::string_view;

void check(bool ok, const char *reason) {
    if (!ok) reject(std::string("AMDGPU: ") + reason);
}

// File offsets are never GPU addresses. Read little-endian ELF fields from
// bounded spans (the ELF need not be aligned in the host's image buffer).
struct Bytes {
    std::span<const uint8_t> data;

    Bytes sub(uint64_t pos, uint64_t size) const {
        check(pos <= data.size() && size <= data.size() - pos, "truncated ELF or metadata");
        return {data.subspan(size_t(pos), size_t(size))};
    }
    uint32_t byte(size_t i) const { return sub(i, 1).data.front(); }
    uint32_t u16(size_t i) const { return byte(i) | byte(i + 1) << 8; }
    uint32_t u32(size_t i) const { return u16(i) | u16(i + 2) << 16; }
    uint64_t u64(size_t i) const { return u32(i) | uint64_t(u32(i + 4)) << 32; }
    Text text() const { return {reinterpret_cast<const char *>(data.data()), data.size()}; }
    Text symbol(uint32_t pos) const {
        check(pos < data.size(), "invalid symbol offset");
        auto s = text().substr(pos, 256);
        auto end = s.find('\0');
        check(end != Text::npos, "invalid symbol length");
        return s.substr(0, end);
    }
};

// AMDHSA code object v6 uses MessagePack. Restrict the schema and size before
// allocating. Integers in MessagePack, unlike the ELF container, are big-endian.
struct Node {
    enum Type { number, string, array, map, boolean } type{};
    uint64_t n{};
    Text s{};
    std::vector<Node> entries;

    const Node *find(Text key) const {
        check(type == map, "metadata map expected");
        for (size_t i = 0; i < entries.size(); i += 2)
            if (entries[i].s == key) return &entries[i + 1];
        return nullptr;
    }
    const Node &get(Text key) const {
        if (auto *value = find(key)) return *value;
        reject("AMDGPU: missing metadata " + std::string(key));
    }
    uint32_t u32() const {
        check(type == number && n <= UINT32_MAX, "expected metadata u32");
        return uint32_t(n);
    }
    Text str() const {
        check(type == string, "expected metadata string");
        return s;
    }
    const auto &list() const {
        check(type == array, "expected metadata array");
        return entries;
    }
};

struct Reader {
    Bytes data;
    size_t pos{}, nodes{};

    uint64_t be(unsigned bytes) {
        auto part = data.sub(pos, bytes);
        pos += bytes;
        uint64_t value{};
        for (auto b : part.data) value = (value << 8) | b;
        return value;
    }

    Node read(unsigned depth = 0) {
        check(depth < 12 && ++nodes <= 131072, "metadata limit");
        auto tag = unsigned(be(1));
        Node a;
        if (tag < 128) a.n = tag;
        else if (tag >= 0xcc && tag <= 0xcf) a.n = be(1u << (tag - 0xcc));
        else if (tag == 0xc2 || tag == 0xc3) { a.type = Node::boolean; a.n = tag == 0xc3; }
        else if ((tag & 0xe0) == 0xa0 || (tag >= 0xd9 && tag <= 0xdb)) {
            size_t len = tag < 0xc0 ? tag & 31 : size_t(be(1u << (tag - 0xd9)));
            check(len <= 4096, "metadata string too long");
            a.type = Node::string;
            a.s = data.sub(pos, len).text();
            pos += len;
        } else {
            bool map = (tag & 0xf0) == 0x80 || tag == 0xde || tag == 0xdf;
            check(map || (tag & 0xf0) == 0x90 || tag == 0xdc || tag == 0xdd,
                  "unsupported MessagePack type");
            auto count = tag < 0xc0 ? tag & 15 : be((tag & 1) ? 4 : 2);
            check(count <= 4096, "oversized metadata collection");
            a.type = map ? Node::map : Node::array;
            std::map<Text, bool> keys;
            for (size_t i = 0; i < count; ++i) {
                if (map) {
                    auto key = read(depth + 1);
                    check(keys.emplace(key.str(), true).second, "duplicate metadata key");
                    a.entries.push_back(std::move(key));
                }
                a.entries.push_back(read(depth + 1));
            }
        }
        return a;
    }
};

struct Section {
    uint32_t type, link, info;
    uint64_t flags, entsize;
    Bytes contents;
};

struct Object {
    std::vector<Section> sections;
    unsigned symtab{}, note{};

    const Section &section(unsigned index) const {
        check(index < sections.size(), "invalid section index");
        return sections[index];
    }

    Object(Bytes f, bool rdna) {
        check(f.u32(0) == 0x464c457f && f.u32(4) == 0x40010102 && f.byte(8) == 4 &&
              f.u16(16) == 1 && f.u16(18) == 224 && f.u32(20) == 1 &&
              !f.u64(24) && !f.u64(32) && f.u16(52) == 64 && !f.u16(56) && f.u16(58) == 64,
              "expected little-endian AMDHSA v6 ELF64 relocatable object");
        const auto flags = f.u32(48);
        check(rdna ? flags == 0x36 : (flags & ~0x300u) == 0x2c, "ELF target mismatch");
        const auto count = f.u16(60);
        check(count && count <= 4096 && f.u16(62) < count, "invalid ELF section count");
        const auto table = f.sub(f.u64(40), count * 64);
        for (unsigned i = 0; i < count; ++i) {
            auto h = table.sub(i * 64, 64);
            auto type = h.u32(4);
            check(type != 8 && type != 9 && !(h.u64(8) & 0x800), "unsupported ELF section");
            sections.push_back({type, h.u32(40), h.u32(44), h.u64(8), h.u64(56),
                                f.sub(h.u64(24), h.u64(32))});
            if (type == 2) { check(!symtab, "duplicate symbol table"); symtab = i; }
            if (type == 7) { check(!note, "duplicate note"); note = i; }
        }
        check(symtab && note && section(0).type == 0, "missing AMDGPU symbols or metadata");
    }

    Node metadata() const {
        const auto &n = section(note).contents;
        check(n.u32(0) == 7 && n.sub(12, 7).text() == Text("AMDGPU\0", 7) && n.u32(8) == 32 &&
              n.data.size() == 20 + ((uint64_t(n.u32(4)) + 3) & ~3ull), "invalid AMDGPU note");
        Reader r{n.sub(20, n.u32(4))};
        auto root = r.read();
        check(r.pos == r.data.data.size(), "trailing metadata");
        return root;
    }

    // Resolve the descriptor's single R_AMDGPU_REL64 by symbol identity.
    // We never link code, interpret relocated host pointers or search for
    // instruction signatures in arbitrary ELF data.
    std::pair<Bytes, Bytes> select(Text name, Text descriptor) const {
        const auto &table = section(symtab);
        const auto &strings = section(table.link);
        auto syms = table.contents;
        check(table.entsize == 24 && !(syms.data.size() % 24) && syms.data.size() <= 24 * 4096 &&
              strings.type == 3, "invalid ELF symbol table");
        Bytes code{}, kd{};
        uint64_t kd_at{}, function{};
        unsigned rodata{};
        for (size_t i = 0; i < syms.data.size(); i += 24) {
            const auto rec = syms.sub(i, 24);
            auto key = strings.contents.symbol(rec.u32(0));
            if (key != name && key != descriptor) continue;
            const auto &s = section(rec.u16(6));
            auto start = rec.u64(8), size = rec.u64(16);
            check(s.type == 1, "expected a PROGBITS section");
            if (key == name) {
                check(!function && i && rec.byte(4) == 0x12 && s.flags == 6 &&
                      !(start % 256) && !(size % 4) && size && size <= 262144, "bad kernel symbol");
                code = s.contents.sub(start, size);
                function = i / 24;
            } else {
                check(!rodata && rec.byte(4) == 0x11 && s.flags == 2 &&
                      !(start % 64) && size == 64, "bad kernel descriptor");
                kd = s.contents.sub(start, size);
                kd_at = start;
                rodata = rec.u16(6);
            }
        }
        check(rodata && function, "missing kernel or descriptor symbol");
        unsigned matches{};
        for (const auto &s : sections) {
            if (s.type != 4) continue;
            // Clang may emit unwind/debug relocations. Nothing in those
            // sections is loaded. Code relocations would require a linker.
            if (s.info != rodata) {
                const auto &target = section(s.info);
                check(target.type == 1 && !(target.flags & 4), "unsupported code relocations");
                continue;
            }
            check(s.link == symtab && s.entsize == 24 &&
                  !(s.contents.data.size() % 24) && s.contents.data.size() <= 24 * 4096,
                  "unsupported relocations");
            for (size_t i = 0; i < s.contents.data.size(); i += 24) {
                auto rel = s.contents.sub(i, 24);
                auto at = rel.u64(0);
                check(at % 64 == 16 && (rel.u64(8) & UINT32_MAX) == 5 && rel.u64(16) == 16,
                      "unsupported descriptor relocation");
                if (at == kd_at + 16) {
                    check((rel.u64(8) >> 32) == function, "descriptor targets another function");
                    ++matches;
                }
            }
        }
        check(matches == 1 && !kd.u64(16), "missing or duplicate kernel relocation");
        return {code, kd};
    }
};

void parameters(Machine &m, Kernel &k, const Node &meta) {
    unsigned len = meta.get(".kernarg_segment_size").u32();
    check(len && len <= 65536 && meta.get(".kernarg_segment_align").u32() == 8,
          "unsupported kernarg segment");
    k.parameters.resize(len);
    k.defined.resize(len);
    std::vector<bool> used(len);
    size_t arg{};
    for (const auto &field : meta.get(".args").list()) {
        auto at = field.get(".offset").u32(), size = field.get(".size").u32();
        check((size == 2 || size == 4 || size == 8) && at % size == 0 && at <= len &&
              size <= len - at, "invalid argument layout");
        for (unsigned i = at; i < at + size; ++i) {
            check(!used[i], "overlapping arguments");
            used[i] = true;
        }
        auto kind = field.get(".value_kind").str();
        uint64_t value{};
        if (kind.starts_with("hidden_")) {
            // Uniform, padded 1-D launches. Unavailable queue, hostcall and
            // other runtime pointers remain undefined, never a null fallback.
            if (kind == "hidden_block_count_x") value = m.result.groups;
            else if (kind == "hidden_group_size_x") value = m.result.local_size;
            else if (kind == "hidden_block_count_y" || kind == "hidden_block_count_z" ||
                     kind == "hidden_group_size_y" || kind == "hidden_group_size_z" ||
                     kind == "hidden_grid_dims") value = 1;
            else if (!kind.starts_with("hidden_global_offset_") &&
                     !kind.starts_with("hidden_remainder_")) continue;
        } else {
            if (kind == "global_buffer") {
                auto space = field.get(".address_space").str();
                check(size == 8 && (space == "global" || space == "generic"),
                      "unsupported pointer argument");
            } else check(kind == "by_value" && size >= 4, "unsupported argument");
            check(arg < m.job.args.size(), "missing argument");
            value = m.job.args[arg++];
        }
        check(size == 8 || !(value >> (size * 8)), "argument overflow");
        for (unsigned i = 0; i < size; ++i) {
            k.parameters[at + i] = uint8_t(value >> (i * 8));
            k.defined[at + i] = true;
        }
    }
    check(arg == m.job.args.size(), "unexpected argument");
}

} // namespace

Kernel bind(Machine &m) {
    const bool rdna = m.job.target == Backend::gfx1030;
    Object object({m.job.image}, rdna);
    const auto root = object.metadata();
    const auto &version = root.get("amdhsa.version").list();
    check(version.size() == 2 && version[0].u32() == 1 && version[1].u32() == 2 &&
          root.get("amdhsa.target").str() ==
          "amdgcn-amd-amdhsa-unknown-" + std::string(backend(m.job.target).name),
          "incompatible AMDHSA metadata or target");
    const Node *selected = nullptr;
    for (const auto &entry : root.get("amdhsa.kernels").list()) {
        if (entry.get(".name").str() == m.job.entry) {
            check(!selected, "duplicate kernel");
            selected = &entry;
        }
    }
    check(selected, "kernel not found");
    const auto &meta = *selected;
    auto sym = meta.get(".symbol").str();
    check(sym == std::string(m.job.entry) + ".kd", "incorrect descriptor name");
    const auto [code, kd] = object.select(m.job.entry, sym);
    auto field = [&](Text key) { return meta.get(key).u32(); };
    check(!field(".group_segment_fixed_size") && !field(".private_segment_fixed_size") &&
          !field(".sgpr_spill_count") && !field(".vgpr_spill_count") &&
          meta.get(".uses_dynamic_stack").type == Node::boolean && !meta.get(".uses_dynamic_stack").n &&
          field(".wavefront_size") == backend(m.job.target).lanes, "unsupported kernel resources");
    unsigned limit = field(".max_flat_workgroup_size");
    if (auto *shape = meta.find(".reqd_workgroup_size")) {
        const auto &dims = shape->list();
        check(dims.size() == 3 && dims[1].u32() == 1 && dims[2].u32() == 1,
              "expected a 1-D workgroup");
        m.shape(dims[0].u32());
    } else {
        m.shape(m.job.local_size ? m.job.local_size : limit);
    }
    check(m.result.local_size <= limit, "workgroup exceeds kernel limit");
    Kernel k;
    parameters(m, k, meta);
    const auto props = kd.u16(56), r1 = kd.u32(48), r2 = kd.u32(52);
    check(!kd.u64(0) && kd.u32(8) == k.parameters.size() && !kd.u32(12) &&
          !kd.u64(24) && !kd.u64(32) && !kd.u64(40) && !kd.u16(58) && !kd.u32(60) &&
          (r1 & ~0x3ffu) == (rdna ? 0xe0af0000u : 0x00af0000u) &&
          !(r2 & ~0x1bbeu) && (r2 & 0x80) && (props & ~0x3fu) == (rdna ? 0x400u : 0u) &&
          (props & 8), "unsupported kernel descriptor mode");
    k.scalar_count = field(".sgpr_count");
    k.vector_count = field(".vgpr_count");
    k.workitem_dims = 1 + ((r2 >> 11) & 3);
    if (props & 2) k.dispatch_sgpr = 4 * (props & 1);
    k.kernarg_sgpr = 4 * (props & 1) + 2 * unsigned(std::popcount(props & 6));
    k.group_sgpr = k.kernarg_sgpr + 2 + 2 * unsigned(std::popcount(props & 0x30));
    k.group_dims = 1 + unsigned(std::popcount(r2 & 0x300));
    check(k.group_sgpr == ((r2 >> 1) & 31) && k.scalar_count <= 102 &&
          k.group_sgpr + k.group_dims <= k.scalar_count &&
          k.workitem_dims <= 3 && k.vector_count >= k.workitem_dims && k.vector_count <= 256 &&
          k.vector_count <= ((r1 & 63) + 1) * (rdna ? 8 : 4), "invalid kernel registers");
    for (size_t off = 0; off < code.data.size(); off += 4) k.words.push_back(code.u32(off));
    return k;
}

} // namespace gemu::compute::detail::amd
