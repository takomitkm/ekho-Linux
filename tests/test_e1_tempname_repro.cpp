/* E1 regression: Audio::genTempFilename() must atomically create unique files
 * across processes AND threads (mkstemp, not static counter + PID).
 *
 * Every raw return value from all 3*3 + 4*3 = 21 calls is collected into a
 * vector without deduplication; the test then asserts exactly 21 raw results,
 * no empty path, exactly 21 unique paths, that each file already exists at
 * return time (stat, i.e. mkstemp actually created it), that each is
 * independently writable/readable, and finally removes them.
 */
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <sndfile.h>

#include "audio.h"

using ekho::Audio;

static void child_report(int pipefd, int calls) {
    for (int i = 0; i < calls; ++i) {
        std::string p = Audio::genTempFilename();
        if (p.empty()) _exit(2);
        std::string line = p + "\n";
        ssize_t n = write(pipefd, line.data(), line.size());
        if (n < 0) _exit(4);
    }
    close(pipefd);
    _exit(0);
}

int main() {
    const int CHILD_PROCS = 3, CHILD_CALLS = 3, THREADS = 4, THREAD_CALLS = 3;
    const int EXPECTED = CHILD_PROCS * CHILD_CALLS + THREADS * THREAD_CALLS;  // 21

    std::printf("E1: mkstemp uniqueness, raw results collected (no early dedup)\n");
    std::fflush(stdout);

    std::vector<std::string> allPaths;   // raw, in order, duplicates preserved

    for (int c = 0; c < CHILD_PROCS; ++c) {
        int fds[2];
        if (pipe(fds) != 0) { std::perror("pipe"); return 1; }
        pid_t pid = fork();
        if (pid == 0) { close(fds[0]); child_report(fds[1], CHILD_CALLS); }
        close(fds[1]);
        std::string buf;
        char tmp[512];
        ssize_t n;
        while ((n = read(fds[0], tmp, sizeof(tmp))) > 0) buf.append(tmp, static_cast<size_t>(n));
        close(fds[0]);
        int status = 0;
        waitpid(pid, &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            std::fprintf(stderr, "FAIL: child %d exited status=%d\n", c, status);
            return 1;
        }
        size_t pos = 0;
        while (pos < buf.size()) {
            size_t nl = buf.find('\n', pos);
            if (nl == std::string::npos) break;
            allPaths.push_back(buf.substr(pos, nl - pos));
            pos = nl + 1;
        }
    }

    std::mutex mx;
    std::vector<std::thread> threads;
    for (int t = 0; t < THREADS; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < THREAD_CALLS; ++i) {
                std::string p = Audio::genTempFilename();
                std::lock_guard<std::mutex> lk(mx);
                allPaths.push_back(p);   // raw result, even if empty/dup
            }
        });
    }
    for (auto& th : threads) th.join();

    int failures = 0;
    if (static_cast<int>(allPaths.size()) != EXPECTED) {
        std::fprintf(stderr, "FAIL: raw results %zu, expected exactly %d\n",
                     allPaths.size(), EXPECTED);
        ++failures;
    }
    int emptyCount = 0;
    for (const auto& p : allPaths) if (p.empty()) ++emptyCount;
    if (emptyCount) {
        std::fprintf(stderr, "FAIL: %d empty paths\n", emptyCount);
        ++failures;
    }
    std::set<std::string> unique(allPaths.begin(), allPaths.end());
    if (static_cast<int>(unique.size()) != EXPECTED) {
        std::fprintf(stderr, "FAIL: %zu unique paths, expected exactly %d (collision!)\n",
                     unique.size(), EXPECTED);
        for (const auto& p : allPaths) std::fprintf(stderr, "  raw: '%s'\n", p.c_str());
        ++failures;
    }
    for (const auto& p : allPaths) {
        if (p.empty()) continue;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) {
            std::fprintf(stderr, "FAIL: path returned by genTempFilename does not exist: '%s'\n", p.c_str());
            ++failures;
            continue;
        }
        {
            std::ofstream out(p, std::ios::binary);
            out << "e1";
        }
        {
            std::ifstream in(p, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());
            if (content != "e1") {
                std::fprintf(stderr, "FAIL: cannot write/read '%s'\n", p.c_str());
                ++failures;
            }
        }
        std::remove(p.c_str());
    }
    // Regression for the E1 suffix removal: a temporary WAV created by
    // genTempFilename() has no ".mp3" suffix and its random last char can be
    // '3'. readPcmFromAudioFile() must not route it to the MP3 decoder just
    // because of the last character (it used to test filepath.back() == '3').
    {
        const char* wavPath = "/tmp/e1-wav-name-ends-3";
        SF_INFO si;
        std::memset(&si, 0, sizeof si);
        si.samplerate = 44100;
        si.channels = 1;
        si.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
        SNDFILE* sf = sf_open(wavPath, SFM_WRITE, &si);
        if (!sf) {
            std::fprintf(stderr, "FAIL: cannot create WAV fixture\n");
            ++failures;
        } else {
            short data[100];
            for (int i = 0; i < 100; ++i) data[i] = static_cast<short>(i);
            sf_writef_short(sf, data, 100);
            sf_close(sf);
            Audio a;
            int size = -1;
            short* pcm = a.readPcmFromAudioFile(wavPath, size);
            if (!pcm || size != 100) {
                std::fprintf(stderr,
                    "FAIL: WAV path ending in '3' was misrouted (pcm=%p size=%d)\n",
                    (void*)pcm, size);
                ++failures;
            } else {
                std::printf("PASS: WAV path ending in '3' read as WAV (size=%d)\n", size);
            }
            delete[] pcm;
            std::remove(wavPath);
        }
    }

    if (failures) {
        std::fprintf(stderr, "FAIL: %d failure group(s)\n", failures);
        return 1;
    }
    std::printf("PASS: %d raw calls, %zu unique files, all existed/writable/cleaned\n",
                EXPECTED, unique.size());
    return 0;
}
