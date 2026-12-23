/* B1 regression: Audio::readShortFrames() stereo expansion must stay within
 * the caller's declared size and duplicate each mono sample into both channels.
 * Upstream's loop started at i=monoSize, writing buffer[size] and [size+1]
 * when sonic returned a full read (monoSize==size/2).
 * Canary bytes sit just past `size` (still inside the vector allocation) to
 * detect logical out-of-bounds writes without ASan; CI also builds with ASan.
 */
#include <cstdio>
#include <vector>

#include "audio.h"
#include "sonic.h"

using ekho::Audio;

int main() {
    std::printf("B1: readShortFrames full read + canary + output content\n");
    std::fflush(stdout);

    Audio a;
    a.setInputSampleRate(44100);
    a.initProcessor(44100, 2);
    if (!a.processorStream) { std::fprintf(stderr, "FAIL: no sonic stream\n"); return 1; }

    const int size = 64;                // caller buffer shorts
    const int mono = size / 2;          // 32 mono frames -> full read
    std::vector<short> src(mono);
    for (int i = 0; i < mono; ++i) src[i] = static_cast<short>(1000 + i);
    sonicWriteShortToStream(a.processorStream, src.data(), mono);
    sonicFlushStream(a.processorStream);   // do not depend on real-time buffering

    std::vector<short> buf(size + 4, 0);
    const short CANARY = 0x1234;
    for (int i = size; i < size + 4; i++) buf[i] = CANARY;

    int got = a.readShortFrames(buf.data(), size);
    if (got != size) {
        std::fprintf(stderr, "FAIL: expected %d samples, got %d\n", size, got);
        return 1;
    }
    for (int i = 0; i < mono; ++i) {
        if (buf[2 * i] != src[i] || buf[2 * i + 1] != src[i]) {
            std::fprintf(stderr, "FAIL: stereo[%d]=(%d,%d), expected (%d,%d)\n",
                         i, buf[2 * i], buf[2 * i + 1], src[i], src[i]);
            return 1;
        }
    }
    for (int i = size; i < size + 4; i++) {
        if (buf[i] != CANARY) {
            std::fprintf(stderr,
                "FAIL: canary at %d overwritten (0x%04X), readShortFrames wrote past size=%d\n",
                i, static_cast<unsigned>(buf[i]), size);
            return 1;
        }
    }
    std::printf("PASS: got=%d, stereo content intact, canary intact\n", got);
    return 0;
}
