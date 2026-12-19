/* B1 repro: Audio::readShortFrames() stereo expansion writes one frame past
 * the caller's buffer when sonic returns a full read (monoSize==size/2).
 * Upstream loop starts at i=monoSize; fixed loop starts at monoSize-1.
 * The test fills sonic with size/2 mono frames, calls readShortFrames with a
 * canary tail, and asserts the canary is untouched. Reverted fix -> red.
 */
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio.h"
#include "sonic.h"

using ekho::Audio;

int main() {
    std::printf("B1: readShortFrames must not write past the buffer\n");
    std::fflush(stdout);

    Audio a;
    a.initProcessor(44100, 2);
    if (!a.processorStream) { std::fprintf(stderr, "FAIL: no sonic stream\n"); return 1; }

    const int size = 64;                // caller buffer shorts
    const int mono = size / 2;          // 32 mono frames -> full read
    std::vector<short> src(mono, 1000);
    sonicWriteShortToStream(a.processorStream, src.data(), mono);

    std::vector<short> buf(size + 4, 0);
    const short CANARY = 0x1234;
    for (int i = size; i < size + 4; i++) buf[i] = CANARY;

    int got = a.readShortFrames(buf.data(), size);
    for (int i = size; i < size + 4; i++) {
        if (buf[i] != CANARY) {
            std::fprintf(stderr,
                "FAIL: canary at %d overwritten (0x%04X), readShortFrames wrote past size=%d\n",
                i, static_cast<unsigned>(buf[i]), size);
            return 1;
        }
    }
    std::printf("PASS: canary intact, got=%d\n", got);
    return 0;
}
