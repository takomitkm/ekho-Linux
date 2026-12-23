/* B6b behaviour regression: loadEkhoDict() must reject symbolCode ==
 * SYMBOL_ARRAY_SIZE (16384) both in the main record and inside a word, and
 * accept the highest legal index SYMBOL_ARRAY_SIZE - 1 (16383).
 * Exercises the three >= checks and the wordList error-path cleanup.
 */
#include "check.h"

#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "ekho_dict.h"

using ekho::Dict;
using namespace ektest;

namespace {
void put16(std::vector<unsigned char>& b, unsigned int v) {
    b.push_back(static_cast<unsigned char>(v & 0xff));
    b.push_back(static_cast<unsigned char>((v >> 8) & 0xff));
}
void writeFile(const char* path, const std::vector<unsigned char>& b) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}
}  // namespace

int main() {
    const unsigned int LIMIT = Dict::SYMBOL_ARRAY_SIZE;  // 16384

    EK_SECTION("B6b: main record symbolCode == SYMBOL_ARRAY_SIZE rejected");
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, LIMIT); put16(b, 0);
        writeFile("/tmp/b6b-main.dict", b);
        std::unique_ptr<Dict> d(new Dict());
        EK_EQ(d->loadEkhoDict("/tmp/b6b-main.dict"), -1);
        std::remove("/tmp/b6b-main.dict");
    }

    EK_SECTION("B6b: word-internal symbolCode == SYMBOL_ARRAY_SIZE rejected");
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, 0); put16(b, 1);   // main record, 1 word
        put16(b, 0x4E01); put16(b, LIMIT);            // word char + bad symbol
        writeFile("/tmp/b6b-word.dict", b);
        std::unique_ptr<Dict> d(new Dict());
        EK_EQ(d->loadEkhoDict("/tmp/b6b-word.dict"), -1);
        std::remove("/tmp/b6b-word.dict");
    }

    EK_SECTION("B6b: highest legal symbolCode (SYMBOL_ARRAY_SIZE - 1) accepted");
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, LIMIT - 1); put16(b, 0);
        writeFile("/tmp/b6b-ok.dict", b);
        std::unique_ptr<Dict> d(new Dict());
        EK_EQ(d->loadEkhoDict("/tmp/b6b-ok.dict"), 0);
        std::remove("/tmp/b6b-ok.dict");
    }

    return summary("test_dict_symbol_bounds");
}
