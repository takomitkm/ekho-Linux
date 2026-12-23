/* B1 regression: Audio::readShortFrames() stereo expansion must stay within
 * the caller's declared size and duplicate each mono sample into both channels.
 * Upstream's loop started at i=monoSize, writing buffer[size] and [size+1]
 * when sonic returned a full read (monoSize==size/2).
 *
 * Oracle layering (second audit):
 *  - The canary sits just past `size` but still INSIDE the vector allocation,
 *    so ASan's redzone cannot see that write: the canary is an independent
 *    API-boundary oracle, not an ASan-verified check. The ASan build still
 *    guards the rest of the code path.
 *  - Cases: full read (canary + every stereo sample), zero frames (nothing
 *    written, alternating sentinel intact), multi-block drain (full reads +
 *    a partial tail, every returned sample checked in order, untouched tail
 *    sentinel), odd size (size/2 floor), mono channels==1 (no doubling,
 *    exact passthrough).
 */
#include <cstdio>
#include <vector>

#include "audio.h"
#include "sonic.h"

using ekho::Audio;

static int g_failures = 0;

#define FAIL(...)                                  \
    do {                                           \
        std::fprintf(stderr, "FAIL: " __VA_ARGS__); \
        std::fprintf(stderr, "\n");                \
        ++g_failures;                              \
    } while (0)

static const short CANARY = 0x1234;

static bool checkCanary(const std::vector<short>& buf, int size, const char* label) {
    for (int i = size; i < size + 4; ++i) {
        if (buf[static_cast<size_t>(i)] != CANARY) {
            FAIL("[%s] canary at %d overwritten (0x%04X), readShortFrames wrote past size=%d",
                 label, i, static_cast<unsigned>(buf[static_cast<size_t>(i)]), size);
            return false;
        }
    }
    return true;
}

int main() {
    std::printf("B1: readShortFrames full read + canary + content + multi-block/zero/mono\n");
    std::fflush(stdout);

    // ---------- Case 1: full stereo read ----------
    {
        Audio a;
        a.setInputSampleRate(44100);
        a.initProcessor(44100, 2);
        if (!a.processorStream) { FAIL("no sonic stream"); return 1; }

        const int size = 64;                // caller buffer shorts
        const int mono = size / 2;          // 32 mono frames -> full read
        std::vector<short> src(mono);
        for (int i = 0; i < mono; ++i) src[i] = static_cast<short>(1000 + i);
        sonicWriteShortToStream(a.processorStream, src.data(), mono);
        sonicFlushStream(a.processorStream);   // do not depend on real-time buffering

        std::vector<short> buf(size + 4, 0);
        for (int i = size; i < size + 4; i++) buf[i] = CANARY;

        int got = a.readShortFrames(buf.data(), size);
        if (got != size) {
            FAIL("full read: expected %d samples, got %d", size, got);
        } else {
            bool ok = true;
            for (int i = 0; i < mono; ++i) {
                if (buf[2 * i] != src[i] || buf[2 * i + 1] != src[i]) {
                    FAIL("full read: stereo[%d]=(%d,%d), expected (%d,%d)",
                         i, buf[2 * i], buf[2 * i + 1], src[i], src[i]);
                    ok = false;
                    break;
                }
            }
            if (ok && checkCanary(buf, size, "full read"))
                std::printf("PASS [full read]: got=%d, stereo content intact, canary intact\n", got);
        }
    }

    // ---------- Case 2: zero frames (empty stream) ----------
    {
        Audio a;
        a.setInputSampleRate(44100);
        a.initProcessor(44100, 2);

        const int size = 64;
        std::vector<short> buf(size + 4, 0);
        // Alternating sentinel so any write (including the old i=monoSize=0
        // iteration's buffer[1] = buffer[0]) is visible.
        for (int i = 0; i < size; ++i) buf[i] = (i % 2 == 0) ? 0x5A5A : 0x2B2B;
        for (int i = size; i < size + 4; ++i) buf[i] = CANARY;

        int got = a.readShortFrames(buf.data(), size);
        if (got != 0) {
            FAIL("zero frames: expected 0, got %d", got);
        } else {
            bool untouched = true;
            for (int i = 0; i < size; ++i) {
                short want = (i % 2 == 0) ? 0x5A5A : 0x2B2B;
                if (buf[i] != want) {
                    FAIL("zero frames: buffer[%d] changed to %d", i, buf[i]);
                    untouched = false;
                    break;
                }
            }
            if (untouched && checkCanary(buf, size, "zero frames"))
                std::printf("PASS [zero frames]: got=0, buffer untouched, canary intact\n");
        }
    }

    // ---------- Case 3: multi-block drain (full reads + partial tail) ----------
    {
        Audio a;
        a.setInputSampleRate(44100);
        a.initProcessor(44100, 2);

        const int TOTAL = 300;  // mono frames; size=64 -> 32 per full read
        std::vector<short> src(TOTAL);
        for (int i = 0; i < TOTAL; ++i) src[i] = static_cast<short>(1000 + i);
        sonicWriteShortToStream(a.processorStream, src.data(), TOTAL);
        sonicFlushStream(a.processorStream);

        const int size = 64;
        std::vector<short> buf(size + 4, 0);
        int consumed = 0, calls = 0, fullReads = 0, partialReads = 0;
        bool ok = true;
        while (ok && calls < 100) {
            for (int i = 0; i < size; ++i) buf[i] = 0x5A5A;  // sentinel for the tail
            for (int i = size; i < size + 4; ++i) buf[i] = CANARY;
            int got = a.readShortFrames(buf.data(), size);
            ++calls;
            if (got < 0 || got > size || (got % 2) != 0) {
                FAIL("multi-block: call %d returned bad count %d (size=%d)", calls, got, size);
                ok = false;
                break;
            }
            if (got == 0) break;
            if (got == size) ++fullReads; else ++partialReads;
            const int frames = got / 2;
            for (int i = 0; i < frames; ++i) {
                if (consumed + i >= TOTAL) {
                    FAIL("multi-block: got more frames than written (%d >= %d)", consumed + i, TOTAL);
                    ok = false;
                    break;
                }
                if (buf[2 * i] != src[consumed + i] || buf[2 * i + 1] != src[consumed + i]) {
                    FAIL("multi-block: frame %d = (%d,%d), expected (%d,%d)",
                         consumed + i, buf[2 * i], buf[2 * i + 1],
                         src[consumed + i], src[consumed + i]);
                    ok = false;
                    break;
                }
            }
            for (int i = got; ok && i < size; ++i) {
                if (buf[i] != 0x5A5A) {
                    FAIL("multi-block: untouched tail buffer[%d] = 0x%04X", i,
                         static_cast<unsigned>(buf[i]));
                    ok = false;
                }
            }
            if (ok && !checkCanary(buf, size, "multi-block")) ok = false;
            consumed += frames;
        }
        if (ok) {
            if (consumed != TOTAL) {
                FAIL("multi-block: consumed %d frames, wrote %d", consumed, TOTAL);
            } else if (fullReads < 1 || partialReads < 1) {
                FAIL("multi-block: fullReads=%d partialReads=%d (need both)", fullReads, partialReads);
            } else {
                std::printf("PASS [multi-block]: %d frames in %d calls (%d full, %d partial), all samples ok\n",
                            consumed, calls, fullReads, partialReads);
            }
        }
    }

    // ---------- Case 4: odd size (size/2 floor) ----------
    {
        Audio a;
        a.setInputSampleRate(44100);
        a.initProcessor(44100, 2);

        const int size = 33;  // odd: sonic gets 16 mono frames, returns 32 shorts
        std::vector<short> src(20);
        for (int i = 0; i < 20; ++i) src[i] = static_cast<short>(2000 + i);
        sonicWriteShortToStream(a.processorStream, src.data(), 20);
        sonicFlushStream(a.processorStream);

        std::vector<short> buf(size + 4, 0);
        for (int i = 0; i < size; ++i) buf[i] = 0x5A5A;
        for (int i = size; i < size + 4; ++i) buf[i] = CANARY;

        int got = a.readShortFrames(buf.data(), size);
        if (got != 32) {
            FAIL("odd size: expected 32 samples (16 frames*2), got %d", got);
        } else {
            bool ok = true;
            for (int i = 0; i < 16; ++i) {
                if (buf[2 * i] != src[i] || buf[2 * i + 1] != src[i]) {
                    FAIL("odd size: frame %d = (%d,%d), expected (%d,%d)",
                         i, buf[2 * i], buf[2 * i + 1], src[i], src[i]);
                    ok = false;
                    break;
                }
            }
            if (ok && buf[32] != 0x5A5A) {
                FAIL("odd size: buffer[32] = 0x%04X, should be untouched", static_cast<unsigned>(buf[32]));
                ok = false;
            }
            if (ok && checkCanary(buf, size, "odd size"))
                std::printf("PASS [odd size]: got=%d, buffer[32] untouched, canary intact\n", got);
        }
    }

    // ---------- Case 5: mono (channels == 1) passthrough ----------
    {
        Audio a;
        a.setInputSampleRate(44100);
        a.initProcessor(44100, 1);

        const int N = 40;
        std::vector<short> src(N);
        for (int i = 0; i < N; ++i) src[i] = static_cast<short>(3000 + i);
        sonicWriteShortToStream(a.processorStream, src.data(), N);
        sonicFlushStream(a.processorStream);

        const int size = 64;
        std::vector<short> buf(size + 4, 0);
        for (int i = 0; i < size; ++i) buf[i] = 0x5A5A;
        for (int i = size; i < size + 4; ++i) buf[i] = CANARY;

        int got = a.readShortFrames(buf.data(), size);
        if (got != N) {
            FAIL("mono: expected %d samples, got %d", N, got);
        } else {
            bool ok = true;
            for (int i = 0; i < N; ++i) {
                if (buf[i] != src[i]) {
                    FAIL("mono: sample[%d]=%d, expected %d", i, buf[i], src[i]);
                    ok = false;
                    break;
                }
            }
            if (ok && checkCanary(buf, size, "mono"))
                std::printf("PASS [mono]: got=%d, exact passthrough, canary intact\n", got);
        }
    }

    if (g_failures) {
        std::fprintf(stderr, "test_b1_readshortframes: FAIL (%d failure group(s))\n", g_failures);
        return 1;
    }
    std::printf("test_b1_readshortframes: PASS\n");
    return 0;
}
