/* B6b behaviour regression: loadEkhoDict() must reject symbolCode ==
 * SYMBOL_ARRAY_SIZE (16384) both in the main record and inside a word entry,
 * and accept the highest legal index SYMBOL_ARRAY_SIZE - 1.
 *
 * Oracles are value-specific so a wrong-fixture false pass cannot survive:
 *   1. return value (-1 for the two corrupt fixtures, 0 for the legal one);
 *   2. the stderr message must carry the exact bad value (16384): the message
 *      is "Corrupted dictionary (phonetic symbol code out of range): <code>
 *      at line <n>". A truncated/garbage fixture also trips this same check,
 *      but with EOF-derived 0xFFFF (65535) — asserting the value proves the
 *      boundary value under test actually reached the bounds check (a fixture
 *      that was malformed would fail here, see Case 4);
 *   3. no corruption message for the legal fixture.
 *
 * dict record layout (src/ekho_dict.cpp loadEkhoDict, little-endian):
 *   main record: charCode(2) symbolCode(2) wordCount(2)
 *   word record: charCount(2) then per char: charCode(2) symbolCode(2)
 */
#include "check.h"

#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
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
bool writeFile(const char* path, const std::vector<unsigned char>& b) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(b.data()),
              static_cast<std::streamsize>(b.size()));
    return out.good();
}
}  // namespace

static std::unique_ptr<Dict> g_dict;
static std::string g_path;
static int g_rc = 0;
static int runLoad(void*) { return g_rc = g_dict->loadEkhoDict(g_path.c_str()); }

// Redirect cerr into a buffer for the duration of the call; return the text.
static std::string captureCerr(int (*fn)(void*), void* arg) {
    std::ostringstream captured;
    std::streambuf* old = std::cerr.rdbuf(captured.rdbuf());
    fn(arg);
    std::cerr.rdbuf(old);
    return captured.str();
}

int main() {
    const unsigned int LIMIT = Dict::SYMBOL_ARRAY_SIZE;  // 16384

    // ---- Case 1: main record symbolCode == LIMIT -> rejected by bounds check
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, LIMIT); put16(b, 0);
        EK_CHECK(writeFile("/tmp/b6b-main.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-main.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_rc, -1);
        EK_CHECK(err.find("Corrupted dictionary") != std::string::npos);
        EK_CHECK(err.find("16384") != std::string::npos);  // exact bad value
        std::remove("/tmp/b6b-main.dict");
    }

    // ---- Case 2: word-internal symbolCode == LIMIT -> rejected by bounds check
    // word record: charCount=1, then charCode + symbolCode(=LIMIT)
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, 0); put16(b, 1);
        put16(b, 1);              // charCount = 1
        put16(b, 0x4E01); put16(b, LIMIT);
        EK_CHECK(writeFile("/tmp/b6b-word.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-word.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_rc, -1);
        EK_CHECK(err.find("Corrupted dictionary") != std::string::npos);
        EK_CHECK(err.find("16384") != std::string::npos);  // exact bad value
        std::remove("/tmp/b6b-word.dict");
    }

    // ---- Case 3: highest legal symbolCode (LIMIT - 1) accepted, no message
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, LIMIT - 1); put16(b, 0);
        EK_CHECK(writeFile("/tmp/b6b-ok.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-ok.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_rc, 0);
        EK_CHECK(err.find("Corrupted dictionary") == std::string::npos);
        std::remove("/tmp/b6b-ok.dict");
    }

    // ---- Case 4 (mutation detector / fixture-truncation control): a truncated
    // word fixture also returns -1, but the parser reports EOF bytes (0xFFFF =
    // 65535), never the boundary value 16384. If a fixture were malformed
    // (e.g. missing charCount), the value-specific oracle in Cases 1-2 fails
    // even though the loose "any corruption message" check would pass.
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, 0); put16(b, 1);
        put16(b, 1);              // charCount=1 then EOF: no symbol byte
        EK_CHECK(writeFile("/tmp/b6b-trunc.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-trunc.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_rc, -1);
        EK_CHECK(err.find("65535") != std::string::npos);
        EK_CHECK(err.find("16384") == std::string::npos);
        std::remove("/tmp/b6b-trunc.dict");
    }

    return summary("test_dict_symbol_bounds");
}
