/* E1 repro: temp filenames must be unique across concurrent processes.
 * Failure mode: Audio::genTempFilename() uses a static int count starting at
 * 0 in every process, so two processes both produce "<tmp>/ekho1" and clobber
 * each other's audio. Fix: include the PID in the filename.
 * Two child processes each call genTempFilename() once; their outputs must
 * differ. Unfixed code: both print ekho1 -> assertion red.
 */
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "audio.h"

static void child_print() {
    std::string n = ekho::Audio::genTempFilename();
    std::printf("%s\n", n.c_str());
    std::fflush(stdout);
    _exit(0);
}

static std::string run_one() {
    int fds[2];
    if (pipe(fds) != 0) { std::perror("pipe"); exit(1); }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]); close(fds[1]);
        child_print();
    }
    close(fds[1]);
    char buf[512] = {0};
    int n = read(fds[0], buf, sizeof(buf) - 1);
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (n <= 0) return std::string();
    std::string s(buf, static_cast<size_t>(n));
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

int main() {
    std::printf("E1: temp filenames must differ across processes\n");
    std::fflush(stdout);
    std::string a = run_one();
    std::string b = run_one();
    std::printf("A='%s' B='%s'\n", a.c_str(), b.c_str());
    if (a.empty() || b.empty()) { std::fprintf(stderr, "FAIL: no output\n"); return 1; }
    if (a == b) {
        std::fprintf(stderr, "FAIL: two processes generated the same name '%s'\n", a.c_str());
        return 1;
    }
    std::printf("PASS: names differ\n");
    return 0;
}
