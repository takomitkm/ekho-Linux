/* B6b behaviour regression: loadEkhoDict() must reject symbolCode ==
 * SYMBOL_ARRAY_SIZE (16384) both in the main record and inside a word entry,
 * and accept the highest legal index SYMBOL_ARRAY_SIZE - 1.
 *
 * Oracles are threefold so a wrong-fixture false pass cannot survive:
 *   1. return value (-1 for the two corrupt fixtures, 0 for the legal one);
 *   2. the stderr message "Corrupted dictionary" must appear for corrupt
 *      fixtures — proving the target bounds check ran, not a truncation error;
 *   3. the stderr message must NOT appear for the legal fixture.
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
// Redirect cerr into a buffer for the duration of the call.
std::string captureCerr(int (*fn)(void*), void* arg) {
    std::ostringstream captured;
    std::streambuf* old = std::cerr.rdbuf(captured.rdbuf());
    fn(arg);
    std::cerr.rdbuf(old);
    return captured.str();
}
}  // namespace

static std::unique_ptr<Dict> g_dict;
static std::string g_path;
static int runLoad(void*) { return g_dict->loadEkhoDict(g_path.c_str()); }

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
        EK_EQ(g_dict->loadEkhoDict(g_path.c_str()), -1);  // re-run outside capture for rc
        EK_CHECK(err.find("Corrupted dictionary") != std::string::npos);
        std::remove("/tmp/b6b-main.dict");
    }

    // ---- Case 2: word-internal symbolCode == LIMIT -> rejected by bounds check
    // word record: charCount=1, then charCode + symbolCode(=LIMIT)
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, 0); put16(b, 1);
        put16(b, 1);              // charCount = 1   (was missing: truncation bug)
        put16(b, 0x4E01); put16(b, LIMIT);
        EK_CHECK(writeFile("/tmp/b6b-word.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-word.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_dict->loadEkhoDict(g_path.c_str()), -1);
        EK_CHECK(err.find("Corrupted dictionary") != std::string::npos);
        std::remove("/tmp/b6b-word.dict");
    }

    // ---- Case 3: highest legal symbolCode (LIMIT - 1) accepted, no corruption msg
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, LIMIT - 1); put16(b, 0);
        EK_CHECK(writeFile("/tmp/b6b-ok.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-ok.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_dict->loadEkhoDict(g_path.c_str()), 0);
        EK_CHECK(err.find("Corrupted dictionary") == std::string::npos);
        std::remove("/tmp/b6b-ok.dict");
    }

    // ---- Case 4 (mutation detector): a truncated word fixture must NOT produce
    // the corruption message — if it did, the stderr oracle would be meaningless.
    {
        std::vector<unsigned char> b;
        put16(b, 0x4E00); put16(b, 0); put16(b, 1);
        put16(b, 1);              // charCount=1 then EOF: truncated, no symbol byte
        EK_CHECK(writeFile("/tmp/b6b-trunc.dict", b));
        g_dict.reset(new Dict());
        g_path = "/tmp/b6b-trunc.dict";
        std::string err = captureCerr(runLoad, nullptr);
        EK_EQ(g_dict->loadEkhoDict(g_path.c_str()), -1);
        EK_CHECK(err.find("Corrupted dictionary") == std::string::npos);
        std::remove("/tmp/b6b-trunc.dict");
    }

    return summary("test_dict_symbol_bounds");
}
