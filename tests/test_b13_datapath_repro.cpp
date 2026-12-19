/* B13 repro: empty EKHO_DATA_PATH must be treated as unset (fallback search).
 * Failure mode: upstream getDefaultDataPath() uses `if (!path)`; getenv("")
 * returns a non-null empty string, so the branch is skipped and "" returned,
 * leaving the engine with no voice-data path at all.
 * The test constructs a Dict (no voice data needed) and asserts mDataPath is
 * non-empty when EKHO_DATA_PATH="".
 */
#include <cstdlib>
#include <cstdio>
#include <string>

#include "ekho_dict.h"

using ekho::Dict;

int main() {
    std::printf("B13: empty EKHO_DATA_PATH must fall back\n");
    std::fflush(stdout);
    if (setenv("EKHO_DATA_PATH", "", 1) != 0) { std::perror("setenv"); return 1; }

    Dict d;
    if (d.mDataPath.empty()) {
        std::fprintf(stderr,
            "FAIL: empty EKHO_DATA_PATH returned empty path (fallback skipped)\n");
        return 1;
    }
    std::printf("PASS: fell back to '%s'\n", d.mDataPath.c_str());
    return 0;
}
