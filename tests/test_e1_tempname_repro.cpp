/* E1 regression: Audio::genTempFilename() must atomically create unique files
 * across processes AND threads (mkstemp, not static counter + PID).
 *
 * Every raw return value from all calls is collected without early dedup; the
 * test asserts the exact raw count, no empty path, exactly N unique paths,
 * that each file already exists at return time (mkstemp created it), that each
 * is independently writable/readable, and finally removes them.
 *
 * Processes are forked FIRST and then reaped together so their
 * genTempFilename() calls actually overlap in time (a sequential fork/read/
 * wait per child would never race). Threads start on a shared gate and run
 * several rounds. All temp files land in a dedicated mkdtemp directory so the
 * user's default temp dir is never touched and parallel test builds don't
 * collide.
 */
#include <atomic>
#include <condition_variable>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <sndfile.h>

#include "audio.h"

using ekho::Audio;

static int g_failures = 0;
static std::string g_tmpdir;  // isolated temp directory for this run

static void writeWavRamp(const char* path, int frames) {
    SF_INFO si;
    std::memset(&si, 0, sizeof si);
    si.samplerate = 44100;
    si.channels = 1;
    si.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    SNDFILE* sf = sf_open(path, SFM_WRITE, &si);
    if (!sf) return;
    std::vector<short> data(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) data[static_cast<size_t>(i)] = static_cast<short>(i);
    sf_writef_short(sf, data.data(), frames);
    sf_close(sf);
}

// Child: generate `calls` temp names into the isolated directory and write each
// raw path (newline-terminated) to pipefd.
static void child_report(int pipefd, int calls, const std::string& dir) {
    Audio::setTempDirectory(dir);
    for (int i = 0; i < calls; ++i) {
        std::string p = Audio::genTempFilename();
        if (p.empty()) _exit(2);
        std::string line = p + "\n";
        const char* c = line.c_str();
        size_t remaining = line.size();
        while (remaining > 0) {
            ssize_t n = write(pipefd, c, remaining);
            if (n <= 0) _exit(4);
            c += n;
            remaining -= static_cast<size_t>(n);
        }
    }
    close(pipefd);
    _exit(0);
}

// Read a whole pipe into a newline-delimited vector of paths.
static std::vector<std::string> drainPipe(int rfd) {
    std::vector<std::string> out;
    std::string buf;
    char tmp[1024];
    ssize_t n;
    while ((n = read(rfd, tmp, sizeof tmp)) > 0) buf.append(tmp, static_cast<size_t>(n));
    close(rfd);
    size_t pos = 0;
    while (pos < buf.size()) {
        size_t nl = buf.find('\n', pos);
        if (nl == std::string::npos) break;
        out.push_back(buf.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return out;
}

static void checkPathsExist(const std::vector<std::string>& paths) {
    for (const auto& p : paths) {
        if (p.empty()) continue;
        struct stat st;
        if (stat(p.c_str(), &st) != 0) {
            std::fprintf(stderr, "FAIL: genTempFilename path does not exist: '%s'\n", p.c_str());
            ++g_failures;
            continue;
        }
        {
            std::ofstream out(p, std::ios::binary);
            out << "e1";
            out.flush();
        }
        {
            std::ifstream in(p, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());
            if (content != "e1") {
                std::fprintf(stderr, "FAIL: cannot write/read '%s'\n", p.c_str());
                ++g_failures;
            }
        }
        std::remove(p.c_str());
    }
}

int main() {
    const int CHILD_PROCS = 3, CHILD_CALLS = 3;
    const int THREADS = 4, THREAD_CALLS = 3, ROUNDS = 3;
    const int EXPECTED = CHILD_PROCS * CHILD_CALLS + THREADS * THREAD_CALLS * ROUNDS;

    std::printf("E1: mkstemp uniqueness — parallel processes + gated threads\n");
    std::fflush(stdout);

    // Isolated temp directory for the whole run.
    char tmpl[] = "/tmp/ekho-e1-XXXXXX";
    const char* made = mkdtemp(tmpl);
    if (!made) { std::perror("mkdtemp"); return 1; }
    g_tmpdir = std::string(made);
    Audio::setTempDirectory(g_tmpdir);

    std::vector<std::string> allPaths;   // raw, in order, duplicates preserved

    // ---- Phase 1: fork ALL children first, then reap together ----
    struct Child { pid_t pid; int rfd; };
    std::vector<Child> children;
    for (int c = 0; c < CHILD_PROCS; ++c) {
        int fds[2];
        if (pipe(fds) != 0) { std::perror("pipe"); return 1; }
        pid_t pid = fork();
        if (pid == 0) { close(fds[0]); child_report(fds[1], CHILD_CALLS, g_tmpdir); _exit(1); }
        close(fds[1]);
        children.push_back({pid, fds[0]});
    }
    // All children are now running concurrently. Drain + reap each.
    for (auto& ch : children) {
        std::vector<std::string> got = drainPipe(ch.rfd);
        int status = 0;
        waitpid(ch.pid, &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            std::fprintf(stderr, "FAIL: child %d exited status=%d\n", ch.pid, status);
            ++g_failures;
        }
        allPaths.insert(allPaths.end(), got.begin(), got.end());
    }

    // ---- Phase 2: threads released by a shared start gate, several rounds ----
    std::mutex startMx;
    std::condition_variable startCv;
    std::atomic<bool> go{false};
    std::atomic<int> ready{0};
    std::mutex collectMx;
    std::vector<std::thread> threads;
    for (int t = 0; t < THREADS; ++t) {
        threads.emplace_back([&]() {
            {
                std::lock_guard<std::mutex> lk(startMx);
                ready.fetch_add(1);
            }
            startCv.notify_one();
            // Busy-wait on the gate so every thread starts at (near) once.
            while (!go.load(std::memory_order_acquire)) { }
            for (int r = 0; r < ROUNDS; ++r) {
                for (int i = 0; i < THREAD_CALLS; ++i) {
                    std::string p = Audio::genTempFilename();
                    std::lock_guard<std::mutex> lk(collectMx);
                    allPaths.push_back(p);   // raw result, even if empty/dup
                }
            }
        });
    }
    {
        std::unique_lock<std::mutex> lk(startMx);
        startCv.wait(lk, [&] { return ready.load() == THREADS; });
    }
    go.store(true, std::memory_order_release);
    for (auto& th : threads) th.join();

    // ---- Assertions ----
    if (static_cast<int>(allPaths.size()) != EXPECTED) {
        std::fprintf(stderr, "FAIL: raw results %zu, expected exactly %d\n",
                     allPaths.size(), EXPECTED);
        ++g_failures;
    }
    int emptyCount = 0;
    for (const auto& p : allPaths) if (p.empty()) ++emptyCount;
    if (emptyCount) {
        std::fprintf(stderr, "FAIL: %d empty paths\n", emptyCount);
        ++g_failures;
    }
    std::set<std::string> unique(allPaths.begin(), allPaths.end());
    if (static_cast<int>(unique.size()) != EXPECTED) {
        std::fprintf(stderr, "FAIL: %zu unique paths, expected exactly %d (collision!)\n",
                     unique.size(), EXPECTED);
        for (const auto& p : allPaths) std::fprintf(stderr, "  raw: '%s'\n", p.c_str());
        ++g_failures;
    }
    // Every path must live inside the isolated directory (no user temp pollution).
    for (const auto& p : allPaths) {
        if (!p.empty() && p.compare(0, g_tmpdir.size(), g_tmpdir) != 0) {
            std::fprintf(stderr, "FAIL: path '%s' escaped the isolated temp dir '%s'\n",
                         p.c_str(), g_tmpdir.c_str());
            ++g_failures;
        }
    }
    checkPathsExist(allPaths);
    std::printf("PASS: %d raw calls (%d procs x %d + %d threads x %d x %d rounds), %zu unique\n",
                EXPECTED, CHILD_PROCS, CHILD_CALLS, THREADS, THREAD_CALLS, ROUNDS, unique.size());

    /* ================= suffix routing regression (§4.2) =================
     * readPcmFromAudioFile() must route by the ".mp3" suffix, not by the last
     * character. A WAV with no extension whose final character is '3' must be
     * decoded by libsndfile (the old filepath.back()=='3' test misrouted it to
     * mpg123 and returned nullptr); a file with a real ".mp3" suffix must go to
     * the mpg123 path (so WAV bytes there must NOT decode as the 100-frame WAV).
     */
    {
        const std::string wavPath = g_tmpdir + "/e1-wav-name-ends-3";
        writeWavRamp(wavPath.c_str(), 100);
        Audio a;
        int size = -1;
        short* pcm = a.readPcmFromAudioFile(wavPath, size);
        if (!pcm || size != 100 || pcm[0] != 0 || pcm[99] != 99) {
            std::fprintf(stderr,
                "FAIL: WAV path ending in '3' misrouted (pcm=%p size=%d)\n", (void*)pcm, size);
            ++g_failures;
        } else {
            std::printf("PASS [suffix]: WAV ending in '3' (no .mp3) decoded by libsndfile, size=%d\n", size);
        }
        delete[] pcm;
        std::remove(wavPath.c_str());
    }

    // A WAV byte-stream placed at a ".mp3" path: the suffix check must send it
    // to mpg123, so it must NOT come back as the original 100-frame mono WAV.
    {
        const std::string mp3Path = g_tmpdir + "/e1-wav-as-mp3.mp3";
        writeWavRamp(mp3Path.c_str(), 100);
        Audio a;
        int size = -1;
        short* pcm = a.readPcmFromAudioFile(mp3Path, size);
        const bool readAsWav = (pcm && size == 100 && pcm[99] == 99);
        if (readAsWav) {
            std::fprintf(stderr,
                "FAIL: '.mp3' suffix was NOT routed to mpg123 (decoded as WAV, size=%d)\n", size);
            ++g_failures;
        } else {
            std::printf("PASS [suffix]: '.mp3' suffix routed to mpg123 (not decoded as WAV)\n");
        }
        delete[] pcm;
        std::remove(mp3Path.c_str());
    }

    // Cleanup the isolated directory.
    rmdir(g_tmpdir.c_str());

    if (g_failures) {
        std::fprintf(stderr, "FAIL: %d failure group(s)\n", g_failures);
        return 1;
    }
    std::printf("test_e1_tempname: PASS\n");
    return 0;
}
