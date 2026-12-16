// The pak rebuild behind mods (src/game/mods.h), without the game: a made up pak, and any real paks given.
//   mods_check [file.pak ...]
// For each: parsed, rebuilt with nothing replaced (must be the same bytes), and rebuilt with every resource replaced by
// bytes of another length (must parse again, with the same keys in order, each with its new bytes, and each record's
// own offset, size and data size right, and what follows the records kept). Prints PASS or FAIL for each; exits 1 on a FAIL.
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "game/mods.h"

static int g_fails = 0;

static void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    g_fails += !ok;
}

static void Put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; i++) v.push_back(uint8_t(x >> (8 * i)));
}

static uint32_t Get32(const std::vector<uint8_t>& v, size_t at) {
    return uint32_t(v[at]) | uint32_t(v[at + 1]) << 8 | uint32_t(v[at + 2]) << 16 | uint32_t(v[at + 3]) << 24;
}

// a record as the disc has them: flags 0 with a part name (or none), or flags 1
static void Record(std::vector<uint8_t>& p, const std::string& name, const std::string& part, const std::string& data, bool flags1) {
    const size_t at = p.size();
    const size_t size = 24 + name.size() + (flags1 ? 0 : 4 + part.size() + 4) + data.size();
    Put32(p, 1);
    Put32(p, uint32_t(at));
    Put32(p, uint32_t(size));
    Put32(p, flags1 ? 0 : uint32_t(data.size()));
    Put32(p, flags1 ? 1 : 0);
    Put32(p, uint32_t(name.size()));
    p.insert(p.end(), name.begin(), name.end());
    if (!flags1) {
        Put32(p, uint32_t(part.size()));
        p.insert(p.end(), part.begin(), part.end());
        Put32(p, 0);
    }
    p.insert(p.end(), data.begin(), data.end());
}

static void RoundTrip(const std::vector<uint8_t>& pak, const std::string& label) {
    std::vector<mods::PakResource> res;
    size_t end = 0;
    if (!mods::ParsePak(pak, res, end)) {
        Check(false, label + ": parses");
        return;
    }
    Check(true, label + ": parses, " + std::to_string(res.size()) + " resources");
    const auto same = mods::RebuildPak(pak, res, end, [](const std::string&, std::vector<uint8_t>&) { return false; });
    Check(same == pak, label + ": rebuilt with nothing replaced is the same bytes");

    // every resource replaced by its key, repeated a number of times that changes with its place
    size_t i = 0;
    auto made = [&](const std::string& key, size_t n) {
        std::string s;
        for (size_t k = 0; k < 1 + n % 7; k++) s += key;
        return std::vector<uint8_t>(s.begin(), s.end());
    };
    const auto changed = mods::RebuildPak(pak, res, end, [&](const std::string& key, std::vector<uint8_t>& out) {
        out = made(key, i++);
        return true;
    });
    std::vector<mods::PakResource> again;
    size_t end2 = 0;
    if (!mods::ParsePak(changed, again, end2) || again.size() != res.size()) {
        Check(false, label + ": rebuilt with everything replaced parses again with as many resources");
        return;
    }
    bool keys = true, bytes = true, fields = true;
    for (size_t k = 0; k < res.size(); k++) {
        keys &= again[k].key == res[k].key;
        const auto want = made(res[k].key, k);
        bytes &= std::vector<uint8_t>(changed.begin() + again[k].data, changed.begin() + again[k].record + again[k].size) == want;
        fields &= Get32(changed, again[k].record + 4) == again[k].record;
        if (again[k].sized) fields &= Get32(changed, again[k].record + 12) == want.size();
    }
    Check(keys, label + ": the same keys in the same order");
    Check(bytes, label + ": each resource has its new bytes");
    Check(fields, label + ": each record's offset and data size are right");
    Check(changed.size() - end2 == pak.size() - end &&
              std::equal(changed.begin() + end2, changed.end(), pak.begin() + end),
          label + ": what follows the records kept");
}

int main(int argc, char** argv) {
    // made up: a header and pool, a text file, a .mtx with two parts, a flags 1 record, two of one key, and the zeros
    std::vector<uint8_t> pak;
    Put32(pak, 0x00052014);
    Put32(pak, 8);
    for (int k = 0; k < 14; k++) Put32(pak, 0);  // the rest of the header, the pool and the table, as the parser skips them
    Record(pak, "gameinfo\\bonename.txt", "", "\"origin\"\r\n", false);
    Record(pak, "Textures\\Levels\\halls.mtx", "hsw04", std::string(40, 'a'), false);
    Record(pak, "Textures\\Levels\\halls.mtx", "hsf00", std::string(12, 'b'), false);
    Record(pak, "dialogue\\m01_dialogue.ddb", "", std::string(30, 'c'), true);
    Record(pak, "meshes/chars/common/a_weapon.csv", "", "a,b\r\n", false);
    Record(pak, "meshes/chars/common/a_weapon.csv", "", "c,d\r\n", false);
    pak.insert(pak.end(), 32, 0);

    std::vector<mods::PakResource> res;
    size_t end = 0;
    Check(mods::ParsePak(pak, res, end) && res.size() == 6, "made up pak: 6 resources");
    const char* want[] = {"gameinfo\\bonename.txt",  "textures\\levels\\halls.mtx\\hsw04",   "textures\\levels\\halls.mtx\\hsf00",
                          "dialogue\\m01_dialogue.ddb", "meshes\\chars\\common\\a_weapon.csv", "meshes\\chars\\common\\a_weapon.csv.2"};
    bool keys = res.size() == 6;
    for (size_t k = 0; keys && k < 6; k++) keys &= res[k].key == want[k];
    Check(keys, "made up pak: keys lower case with '\\', the part after the name, .2 for the second of a key");
    RoundTrip(pak, "made up pak");

    std::vector<uint8_t> tail = pak;
    for (char c : std::string("xa37dd45ffe100bx")) tail.push_back(uint8_t(c));  // res_null.pak ends so
    RoundTrip(tail, "made up pak with text after the zeros");
    std::vector<uint8_t> broken = pak;
    broken[0] = 0;
    Check(!mods::ParsePak(broken, res, end), "another version: not parsed");

    for (int a = 1; a < argc; a++) {
        std::ifstream f(argv[a], std::ios::binary);
        std::vector<uint8_t> real((std::istreambuf_iterator<char>(f)), {});
        RoundTrip(real, argv[a]);
    }
    return g_fails ? 1 : 0;
}
