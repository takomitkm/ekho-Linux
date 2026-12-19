/* B14 repro: utf8cpp invalid_code_point must not terminate the engine.
 * Failure mode: upstream catches only invalid_utf8/not_enough_room in
 * Character::split(), so a surrogate (ED A0 80) throws invalid_code_point
 * and reaches std::terminate. The repro runs the split in a child process and
 * asserts the child exits cleanly.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later  (test authored for this fork)
 */
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "character.h"

using ekho::Character;

// Child: feed a surrogate and an overlong sequence through Character::split.
// Must return 0 (no terminate, no uncaught exception).
static int child_split() {
    const std::string surrogate("\xED\xA0\x80", 3);
    const std::string overlong("\xC0\x80", 2);
    Character::split(surrogate);
    Character::split(overlong);
    return 0;
}

int main() {
    std::printf("B14: utf8 invalid_code_point must not terminate\n");
    std::fflush(stdout);

    pid_t pid = fork();
    if (pid < 0) { std::perror("fork"); return 1; }
    if (pid == 0) {
        int rc = child_split();
        std::fflush(stdout);
        _exit(rc);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) != pid) { std::perror("waitpid"); return 1; }
    if (WIFSIGNALED(status)) {
        std::fprintf(stderr,
            "FAIL: child died by signal %d (abort/terminate on invalid_code_point)\n",
            WTERMSIG(status));
        return 1;
    }
    if (WEXITSTATUS(status) != 0) {
        std::fprintf(stderr, "FAIL: child exited %d\n", WEXITSTATUS(status));
        return 1;
    }
    std::printf("PASS: child handled invalid UTF-8 without terminating\n");
    return 0;
}
