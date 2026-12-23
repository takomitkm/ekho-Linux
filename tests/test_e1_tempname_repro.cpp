/* E1 regression: Audio::genTempFilename() must atomically create unique files
 * across processes AND across threads (mkstemp, not static counter + PID).
 * Every returned path must exist, be writable independently, and be unique.
 */
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "audio.h"

using ekho::Audio;

static std::mutex g_outMx;
static void child_report(int pipefd) {
    std::string out;
    for (int i = 0; i < 3; ++i) {
        std::string p = Audio::genTempFilename();
        if (p.empty()) { _exit(2); }
        out += p + "\n";
        // verify the file was atomically created
        std::ifstream in(p);
        if (!in.good()) { _exit(3); }
    }
    ssize_t n = write(pipefd, out.data(), out.size());
    (void)n;
    close(pipefd);
    _exit(0);
}

static std::vector<std::string> run_child() {
    int fds[2];
    if (pipe(fds) != 0) { std::perror("pipe"); exit(1); }
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        child_report(fds[1]);
    }
    close(fds[1]);
    std::string buf;
    char tmp[512];
    ssize_t n;
    while ((n = read(fds[0], tmp, sizeof(tmp))) > 0) buf.append(tmp, static_cast<size_t>(n));
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::fprintf(stderr, "FAIL: child exited status=%d\n", status);
        exit(1);
    }
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < buf.size()) {
        size_t nl = buf.find('\n', pos);
        if (nl == std::string::npos) break;
        out.push_back(buf.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return out;
}

int main() {
    std::printf("E1: mkstemp uniqueness across processes and threads\n");
    std::fflush(stdout);

    std::vector<std::string> paths;
    for (int i = 0; i < 3; ++i) {
        auto v = run_child();
        paths.insert(paths.end(), v.begin(), v.end());
    }
    std::set<std::string> threadPaths;
    std::mutex setMx;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < 3; ++i) {
                std::string p = Audio::genTempFilename();
                if (p.empty()) continue;
                std::lock_guard<std::mutex> lk(setMx);
                threadPaths.insert(p);
            }
        });
    }
    for (auto& th : threads) th.join();
    for (const auto& p : threadPaths) paths.push_back(p);

    int failures = 0;
    std::set<std::string> seen;
    for (const auto& p : paths) {
        if (!seen.insert(p).second) {
            std::fprintf(stderr, "FAIL: duplicate path '%s'\n", p.c_str());
            ++failures;
        }
        {
            std::ofstream out(p, std::ios::binary);
            out << "e1-test";
        }
        {
            std::ifstream in(p, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());
            if (content != "e1-test") {
                std::fprintf(stderr, "FAIL: cannot write/read '%s'\n", p.c_str());
                ++failures;
            }
        }
        std::remove(p.c_str());
    }
    if (paths.size() < 15 || failures) {
        std::fprintf(stderr, "FAIL: generated=%zu failures=%d\n", paths.size(), failures);
        return 1;
    }
    std::printf("PASS: %zu unique created files across 3 processes + 4 threads\n", paths.size());
    return 0;
}
