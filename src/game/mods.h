#pragma once
// Mods: files under mods/ in the data folder that the game reads in place of its own (README.md, "Mods")
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace mods {
void Init();  // after the settings load: finds the mods and serves their files

// the pak rebuild, apart from the files (tools/mods_check.cpp tests it)
struct PakResource {
    std::string key;     // lower case, '\\': name, then "\\part" when it has one, then ".2" ... for a second one of that key
    size_t record = 0;   // where its record starts
    size_t size = 0;     // the record's size
    size_t data = 0;     // where its data starts (the data runs to the record's end)
    bool sized = false;  // the record holds the data's size (flags 0), which a new size must change
};
// the resources of a pak in order, and where the records end; false when the bytes are not a pak
bool ParsePak(const std::vector<uint8_t>& pak, std::vector<PakResource>& out, size_t& end);
// the pak with each resource whose key replace returns true for given the bytes it put in data
template <class F>
std::vector<uint8_t> RebuildPak(const std::vector<uint8_t>& pak, const std::vector<PakResource>& res, size_t end, F&& replace);
}  // namespace mods

// ----

namespace mods {
// The pak, as the USA disc has it (TResourceManager::Pak_*; tools/hellmouth_pak.py reads it the same way):
//   header: u32 0x00052014, the string pool's size, ..., the string pool and a table of u16s, then the records
//   record: u32 kind, u32 its own offset, u32 its size, u32 data size, u32 flags, u32 name length, the name; with
//           flags 0 then u32 part length, the part name (a texture's in a .mtx), u32 0, and the data (the record's last
//           data size bytes); with flags 1 the rest of the record is the data
//   one after another, then zeros (and in res_null.pak a line of hex digits), kept as they are
inline bool ParsePak(const std::vector<uint8_t>& p, std::vector<PakResource>& out, size_t& end) {
    out.clear();
    auto u32 = [&](size_t at) {
        return uint32_t(p[at]) | uint32_t(p[at + 1]) << 8 | uint32_t(p[at + 2]) << 16 | uint32_t(p[at + 3]) << 24;
    };
    auto record = [&](size_t r) {
        if (r + 24 > p.size() || u32(r + 4) != r) return false;
        const uint32_t size = u32(r + 8), data = u32(r + 12), flags = u32(r + 16), name = u32(r + 20);
        return name > 0 && name < 260 && 24ull + name <= size && r + size <= p.size() && data <= size && flags <= 1;
    };
    if (p.size() < 0x40 || u32(0) != 0x00052014) return false;
    size_t r = 0x1c;
    while (r + 24 <= p.size() && !record(r)) r++;
    std::unordered_map<std::string, size_t> seen;
    while (record(r)) {
        PakResource res;
        res.record = r;
        res.size = u32(r + 8);
        const uint32_t data = u32(r + 12), flags = u32(r + 16), name = u32(r + 20);
        res.key.assign(reinterpret_cast<const char*>(&p[r + 24]), name);
        if (flags == 0) {
            if (r + 28ull + name > r + res.size) return false;
            const uint32_t part = u32(r + 24 + name);
            if (24ull + name + 4 + part + 4 + data != res.size) return false;
            if (part) res.key += "\\" + std::string(reinterpret_cast<const char*>(&p[r + 28 + name]), part);
            res.data = r + res.size - data;
            res.sized = true;
        } else {
            res.data = r + 24 + name;
        }
        for (char& c : res.key) c = c == '/' ? '\\' : char(c >= 'A' && c <= 'Z' ? c + 32 : c);
        const size_t n = ++seen[res.key];
        if (n > 1) res.key += "." + std::to_string(n);
        out.push_back(std::move(res));
        r += out.back().size;
    }
    end = r;
    // more than that after the last record found is a record of a kind this doesn't know, whose own offset a rebuild
    // would leave wrong: no pak, so the game reads the disc's
    return !out.empty() && p.size() - end <= 4096;
}

template <class F>
std::vector<uint8_t> RebuildPak(const std::vector<uint8_t>& pak, const std::vector<PakResource>& res, size_t end, F&& replace) {
    auto put32 = [](std::vector<uint8_t>& v, size_t at, uint32_t x) {
        for (int i = 0; i < 4; i++) v[at + i] = uint8_t(x >> (8 * i));
    };
    std::vector<uint8_t> out;
    out.reserve(pak.size());
    if (!res.empty()) out.insert(out.end(), pak.begin(), pak.begin() + res[0].record);  // the header, string pool and table
    std::vector<uint8_t> data;
    for (const PakResource& r : res) {
        const size_t at = out.size();
        const size_t head = r.data - r.record;
        out.insert(out.end(), pak.begin() + r.record, pak.begin() + r.data);
        data.clear();
        if (replace(r.key, data))
            out.insert(out.end(), data.begin(), data.end());
        else
            out.insert(out.end(), pak.begin() + r.data, pak.begin() + r.record + r.size);
        const size_t size = out.size() - at;
        put32(out, at + 4, uint32_t(at));    // the record's own offset
        put32(out, at + 8, uint32_t(size));  // its size
        if (r.sized) put32(out, at + 12, uint32_t(size - head));
    }
    out.insert(out.end(), pak.begin() + end, pak.end());  // what follows the last record
    return out;
}
}  // namespace mods
