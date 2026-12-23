/* B13 regression: getDefaultDataPath() must treat an empty EKHO_DATA_PATH as
 * unset and fall back to the search list, while still honouring an explicit
 * valid directory. Runs inside an isolated mkdtemp() cwd so the outcome does
 * not depend on the machine's voice data or cwd.
 *
 * All four scenarios run unconditionally. The expected fallback is derived
 * from the environment: the compiled-in EKHO_DATA_PATH wins before ./ekho-data
 * when that directory exists, and ./ekho-data exists in the isolated cwd, so
 * it wins before any system path otherwise. The core B13 oracle is that the
 * empty-string case behaves exactly like the unset case (the defect returned
 * "" for empty because getenv() gives a non-NULL pointer to "").
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "ekho_dict.h"

using ekho::Dict;

static bool is_dir(const char* p) {
    struct stat st;
    return p && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

int main() {
    std::printf("B13: EKHO_DATA_PATH fallback scenarios (isolated cwd)\n");
    std::fflush(stdout);

    char tmpl[] = "/tmp/ekho-b13-XXXXXX";
    char* root = mkdtemp(tmpl);
    if (!root) { std::perror("mkdtemp"); return 1; }
    std::string dataDir = std::string(root) + "/ekho-data";
    std::string explicitDir = std::string(root) + "/explicit";
    if (mkdir(dataDir.c_str(), 0755) != 0 || mkdir(explicitDir.c_str(), 0755) != 0) {
        std::perror("mkdir"); return 1;
    }
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd))) { std::perror("getcwd"); return 1; }
    if (chdir(root) != 0) { std::perror("chdir"); return 1; }

    const char* compiled =
#ifdef EKHO_DATA_PATH
        EKHO_DATA_PATH;
#else
        "";
#endif
    const std::string fallback =
        (compiled[0] != '\0' && is_dir(compiled)) ? std::string(compiled)
                                                  : std::string("ekho-data");
    std::printf("  (compiled-in path '%s' %s -> expected fallback '%s')\n",
                compiled, is_dir(compiled) ? "exists" : "absent", fallback.c_str());

    int failures = 0;
    auto check = [&](const char* label, const char* envVal, const std::string& want) {
        if (envVal) setenv("EKHO_DATA_PATH", envVal, 1);
        else unsetenv("EKHO_DATA_PATH");
        std::unique_ptr<Dict> d(new Dict());  // heap: Dict is large
        if (d->mDataPath != want) {
            std::fprintf(stderr, "FAIL [%s]: got '%s', want '%s'\n",
                         label, d->mDataPath.c_str(), want.c_str());
            ++failures;
        } else {
            std::printf("PASS [%s]: '%s'\n", label, d->mDataPath.c_str());
        }
    };

    check("unset", nullptr, fallback);
    check("empty", "", fallback);
    check("explicit valid", explicitDir.c_str(), explicitDir);
    check("explicit nonexistent", "/tmp/ekho-b13-does-not-exist", fallback);

    chdir(cwd);
    rmdir(dataDir.c_str());
    rmdir(explicitDir.c_str());
    rmdir(root);
    if (failures) { std::fprintf(stderr, "FAIL: %d scenario(s)\n", failures); return 1; }
    std::printf("PASS: all B13 scenarios\n");
    return 0;
}
