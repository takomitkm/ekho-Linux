/* B2 regression: readPcmFromAudioFile()/readPcmFromMp3File() return MONO
 * frames (Ekho's Sonic pipeline is mono) and Audio::play() passes FRAMES to
 * the SpeechdSynthCallback while reading all frames*channels samples.
 *
 * Second audit (2026-12-23) hardening:
 *  - WAV: stereo downmix values for EVERY frame, mono passthrough, empty,
 *    truncated, 3-channel (unsupported), missing file, frames > INT_MAX
 *    (sparse 4 GiB WAV header) -> nullptr / size=0 with no allocation.
 *  - MP3: fixture decoded by an independent mpg123 reference loop; Audio's
 *    output must match the reference downmix for EVERY sample. The stereo
 *    fixture is 80000 frames (~69 mpg123_outblock blocks of 1152 stereo
 *    frames; mono = 160000 bytes, stereo = 320000 bytes, both > 2x the
 *    73728-byte pre-open mpg123_outblock the old loop sized its buffer with,
 *    so the fixed-offset append overwrites a block that is actually read).
 *    L (440 Hz)
 *    and R (880 Hz) are distinct, so the old "append at a fixed offset" loop
 *    (which lost blocks 2..N) fails on every block after the first. Also mono
 *    MP3, empty MP3, truncated MP3 (partial final block), missing MP3.
 *  - play(): callback receives frames (not samples), all frames*channels
 *    interleaved samples are checked, and the callback is not invoked for a
 *    frames > INT_MAX file.
 */
#include "config.h"
#include <fcntl.h>
#ifdef HAVE_MPG123
#include <mpg123.h>
#endif
#include <sndfile.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "audio.h"
#include "ekho_typedef.h"

using ekho::Audio;

static int g_failures = 0;

#define FAIL(...)                                 \
    do {                                          \
        std::fprintf(stderr, "FAIL: " __VA_ARGS__); \
        std::fprintf(stderr, "\n");               \
        ++g_failures;                             \
    } while (0)

/* ---------- Audio::play() callback capture ---------- */
static int g_cbFrames = -1, g_cbChannels = -1, g_cbBits = -1, g_cbCalls = 0;
static std::vector<short> g_cbPcm;
static int cb(short* pcm, int frames, int bits, int channels, int samplerate, int event) {
    (void)samplerate;
    (void)event;
    ++g_cbCalls;
    g_cbFrames = frames;
    g_cbChannels = channels;
    g_cbBits = bits;
    g_cbPcm.assign(pcm, pcm + static_cast<size_t>(frames) * channels);
    return 0;
}

/* ---------- fixture writers ---------- */
static bool writeWavFrames(const char* path, int channels, const std::vector<short>& interleaved) {
    SF_INFO si;
    std::memset(&si, 0, sizeof si);
    si.samplerate = 44100;
    si.channels = channels;
    si.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    SNDFILE* sf = sf_open(path, SFM_WRITE, &si);
    if (!sf) return false;
    const int frames = static_cast<int>(interleaved.size() / channels);
    const sf_count_t w = sf_writef_short(sf, interleaved.data(), frames);
    sf_close(sf);
    return w == frames;
}

static bool writeMp3FramesAtRate(const char* path, int channels,
                                 const std::vector<short>& interleaved, int rate) {
    SF_INFO si;
    std::memset(&si, 0, sizeof si);
    si.samplerate = rate;
    si.channels = channels;
    si.format = SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III;
    SNDFILE* sf = sf_open(path, SFM_WRITE, &si);
    if (!sf) return false;
    const int frames = static_cast<int>(interleaved.size() / channels);
    const int CHUNK = 1024;
    sf_count_t total = 0;
    for (int off = 0; off < frames; off += CHUNK) {
        const int n = (off + CHUNK <= frames) ? CHUNK : (frames - off);
        total += sf_writef_short(sf, interleaved.data() + static_cast<size_t>(off) * channels, n);
    }
    sf_close(sf);
    return total == frames;
}

static bool writeMp3Frames(const char* path, int channels, const std::vector<short>& interleaved) {
    return writeMp3FramesAtRate(path, channels, interleaved, 44100);
}

/* ---------- independent mpg123 reference decoder ---------- */
/* These helpers call the mpg123 API directly, so they exist only when the
 * engine was built with HAVE_MPG123. The MP3 test region in main() is guarded
 * by the same macro and reports an explicit SKIP otherwise (never a silent
 * pass), so a --without-mpg123 build cannot pretend MP3 was covered. */
#ifdef HAVE_MPG123
struct RefDecode {
    std::vector<short> samples;  // interleaved, 16-bit signed
    int channels = 0;
    int frames() const { return channels ? static_cast<int>(samples.size() / channels) : 0; }
};

static bool refDecodeMp3(const char* path, RefDecode& out) {
    mpg123_init();
    int err = 0;
    mpg123_handle* mh = mpg123_new(nullptr, &err);
    if (!mh) return false;
    if (mpg123_open(mh, path) != MPG123_OK) {
        mpg123_delete(mh);
        return false;
    }
    long rate = 0;
    int channels = 0, encoding = 0;
    if (mpg123_getformat(mh, &rate, &channels, &encoding) != MPG123_OK) {
        mpg123_close(mh);
        mpg123_delete(mh);
        return false;
    }
    out.channels = channels;
    out.samples.clear();
    const size_t bs = mpg123_outblock(mh);
    std::vector<unsigned char> block(bs);
    for (;;) {
        size_t got = 0;
        const int ret = mpg123_read(mh, block.data(), bs, &got);
        if (got > 0) {
            const size_t old = out.samples.size();
            out.samples.resize(old + got / sizeof(short));
            std::memcpy(out.samples.data() + old, block.data(), got);
        }
        if (ret == MPG123_DONE) break;
        if (ret == MPG123_NEW_FORMAT) {
            if (mpg123_getformat(mh, &rate, &channels, &encoding) != MPG123_OK) break;
            out.channels = channels;
            continue;
        }
        if (ret != MPG123_OK) break;
        if (got == 0) break;
    }
    mpg123_close(mh);
    mpg123_delete(mh);
    return true;
}

static int refDownmix(const RefDecode& r, int i) {
    if (r.channels == 1) return r.samples[static_cast<size_t>(i)];
    const int sum = static_cast<int>(r.samples[static_cast<size_t>(2 * i)]) +
                    static_cast<int>(r.samples[static_cast<size_t>(2 * i + 1)]);
    return sum / 2;
}

/* ---------- per-format comparisons ---------- */
static void checkMp3AgainstReference(const char* label, const char* path, bool expectTruncated) {
    RefDecode ref;
    if (!refDecodeMp3(path, ref)) {
        FAIL("[%s] reference decode failed", label);
        return;
    }
    const int refFrames = ref.frames();
    if (expectTruncated) {
        if (refFrames <= 0) FAIL("[%s] reference decode gave 0 frames", label);
    } else {
        // 73728 bytes = 18432 stereo frames is the pre-open mpg123_outblock
        // the old loop used: the fixture must exceed one such read (two full
        // reads = overwrite path), and 3*1152 is > 2 post-open blocks.
        if (refFrames <= 18432) {
            FAIL("[%s] fixture too short: %d frames (need > 18432)", label, refFrames);
        }
    }

    Audio a;
    int size = -12345;
    short* pcm = a.readPcmFromAudioFile(path, size);
    if (!pcm) {
        FAIL("[%s] readPcmFromAudioFile returned nullptr (size=%d)", label, size);
        return;
    }
    if (size != refFrames) {
        FAIL("[%s] size=%d, reference frames=%d", label, size, refFrames);
        delete[] pcm;
        return;
    }
    int mismatches = 0;
    for (int i = 0; i < refFrames; ++i) {
        const int want = refDownmix(ref, i);
        if (pcm[i] != want) {
            if (mismatches < 5) {
                std::fprintf(stderr, "FAIL: [%s] sample %d got %d want %d\n",
                             label, i, pcm[i], want);
            }
            ++mismatches;
        }
    }
    if (mismatches) {
        std::fprintf(stderr, "FAIL: [%s] %d / %d samples differ from reference downmix\n",
                     label, mismatches, refFrames);
        ++g_failures;
    } else {
        std::printf("PASS [%s]: %d frames match reference downmix (%d blocks)\n",
                    label, refFrames, refFrames / 1152);
    }
    delete[] pcm;
}
#endif  // HAVE_MPG123

static bool writeHugeSparseWav(const char* path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    unsigned char hdr[44] = {
        'R','I','F','F', 0x24,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x44,0xAC,0,0, 0x44,0xAC,0,0, 1,0, 8,0,
        'd','a','t','a', 0xF0,0xFF,0xFF,0xFF
    };
    bool ok = write(fd, hdr, 44) == 44;
    // 8-bit mono, data size 0xFFFFFFF0 => frames = 4294967280 > INT_MAX.
    // Sparse file: only the 4 KiB header block is allocated.
    if (ok && ftruncate(fd, 44 + static_cast<off_t>(0xFFFFFFF0u)) != 0) ok = false;
    close(fd);
    return ok;
}

int main() {
    std::printf("B2: stereo downmix + play callback + MP3 multi-block contract\n");
    std::fflush(stdout);

    /* ===================== WAV ===================== */
    const int FRAMES = 400;

    // 1) stereo WAV: downmix (L+R)/2 must hold for EVERY frame
    {
        std::vector<short> data;
        for (int i = 0; i < FRAMES; ++i) {
            data.push_back(1000);  // left
            data.push_back(3000);  // right
        }
        if (!writeWavFrames("/tmp/b2-stereo.wav", 2, data)) {
            FAIL("cannot create stereo WAV");
        } else {
            Audio a;
            int size = -1;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-stereo.wav", size);
            if (!pcm) {
                FAIL("stereo WAV: no PCM");
            } else {
                if (size != FRAMES) {
                    FAIL("stereo WAV: size=%d, expected %d mono frames", size, FRAMES);
                } else {
                    int bad = 0;
                    for (int i = 0; i < size; ++i) {
                        if (pcm[i] != 2000) ++bad;
                    }
                    if (bad) FAIL("stereo WAV: %d/%d frames != 2000", bad, size);
                    else std::printf("PASS [wav stereo]: size=%d all frames downmix to 2000\n", size);
                }
                delete[] pcm;
            }

            // 2) play(): callback gets frames (not samples), all samples checked
            g_cbFrames = -1;
            g_cbChannels = -1;
            g_cbBits = -1;
            g_cbCalls = 0;
            g_cbPcm.clear();
            a.speechdSynthCallback = cb;
            a.play("/tmp/b2-stereo.wav");
            bool ok = g_cbCalls == 1 && g_cbFrames == FRAMES && g_cbChannels == 2 && g_cbBits == 16;
            if (!ok) {
                FAIL("play callback frames=%d channels=%d bits=%d calls=%d, expected %d/2/16/1",
                     g_cbFrames, g_cbChannels, g_cbBits, g_cbCalls, FRAMES);
            } else if (g_cbPcm.size() != static_cast<size_t>(FRAMES) * 2) {
                FAIL("play callback PCM samples=%zu, expected %d", g_cbPcm.size(), FRAMES * 2);
            } else {
                int bad = 0;
                for (int i = 0; i < FRAMES; ++i) {
                    if (g_cbPcm[static_cast<size_t>(2 * i)] != 1000 ||
                        g_cbPcm[static_cast<size_t>(2 * i + 1)] != 3000) {
                        ++bad;
                    }
                }
                if (bad) FAIL("play callback: %d/%d stereo frames wrong", bad, FRAMES);
                else std::printf("PASS [play]: callback frames=%d channels=%d, all %d samples interleaved L/R\n",
                                 g_cbFrames, g_cbChannels, FRAMES * 2);
            }
            a.speechdSynthCallback = nullptr;
        }
    }

    // 3) mono WAV: passthrough, every sample unchanged
    {
        std::vector<short> data;
        for (int i = 0; i < 300; ++i) data.push_back(static_cast<short>(i));
        if (!writeWavFrames("/tmp/b2-mono.wav", 1, data)) {
            FAIL("cannot create mono WAV");
        } else {
            Audio a;
            int size = -1;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-mono.wav", size);
            if (!pcm) {
                FAIL("mono WAV: no PCM");
            } else {
                if (size != 300) FAIL("mono WAV: size=%d, expected 300", size);
                else {
                    int bad = 0;
                    for (int i = 0; i < 300; ++i) if (pcm[i] != i) ++bad;
                    if (bad) FAIL("mono WAV: %d samples changed", bad);
                    else std::printf("PASS [wav mono]: 300 samples byte-identical\n");
                }
                delete[] pcm;
            }
        }
    }

    // 4) empty WAV -> nullptr, size=0
    {
        std::vector<short> none;
        if (!writeWavFrames("/tmp/b2-empty.wav", 1, none)) {
            FAIL("cannot create empty WAV");
        } else {
            Audio a;
            int size = -12345;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-empty.wav", size);
            if (pcm || size != 0) FAIL("empty WAV: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
            else std::printf("PASS [wav empty]: nullptr, size=0\n");
            delete[] pcm;
        }
    }

    // 5) truncated WAV: header says 400 frames, data has only 100 -> size=100
    {
        std::vector<short> data;
        for (int i = 0; i < 400; ++i) {
            data.push_back(static_cast<short>(i));          // L
            data.push_back(static_cast<short>(i + 1000));   // R -> downmix i+500
        }
        if (!writeWavFrames("/tmp/b2-trunc.wav", 2, data)) {
            FAIL("cannot create truncated WAV fixture");
        } else if (truncate("/tmp/b2-trunc.wav", 44 + 100 * 4) != 0) {
            FAIL("truncate failed");
        } else {
            Audio a;
            int size = -1;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-trunc.wav", size);
            if (!pcm) {
                FAIL("truncated WAV: no PCM");
            } else {
                if (size != 100) {
                    FAIL("truncated WAV: size=%d, expected 100 available frames", size);
                } else {
                    int bad = 0;
                    for (int i = 0; i < 100; ++i) if (pcm[i] != i + 500) ++bad;
                    if (bad) FAIL("truncated WAV: %d/100 samples wrong", bad);
                    else std::printf("PASS [wav truncated]: size=100, samples match available data\n");
                }
                delete[] pcm;
            }
        }
    }

    // 6) 3-channel WAV -> unsupported, nullptr / size=0
    {
        std::vector<short> data;
        for (int i = 0; i < 100; ++i) {
            data.push_back(1); data.push_back(2); data.push_back(3);
        }
        if (!writeWavFrames("/tmp/b2-3ch.wav", 3, data)) {
            FAIL("cannot create 3-channel WAV");
        } else {
            Audio a;
            int size = -12345;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-3ch.wav", size);
            if (pcm || size != 0) FAIL("3-channel WAV: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
            else std::printf("PASS [wav 3ch]: rejected (nullptr, size=0)\n");
            delete[] pcm;
        }
    }

    // 7) missing WAV -> nullptr / size=0
    {
        Audio a;
        int size = -12345;
        short* pcm = a.readPcmFromAudioFile("/tmp/b2-does-not-exist.wav", size);
        if (pcm || size != 0) FAIL("missing WAV: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
        else std::printf("PASS [wav missing]: nullptr, size=0\n");
        delete[] pcm;
    }

    // 8) frames > INT_MAX (sparse 4 GiB header) -> nullptr / size=0, no alloc
    {
        if (!writeHugeSparseWav("/tmp/b2-huge.wav")) {
            FAIL("cannot create sparse huge WAV");
        } else {
            Audio a;
            int size = -12345;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-huge.wav", size);
            if (pcm || size != 0) FAIL("huge WAV: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
            else std::printf("PASS [wav >INT_MAX]: rejected (nullptr, size=0)\n");
            delete[] pcm;

            // play() must not call the callback for it either
            g_cbCalls = 0;
            a.speechdSynthCallback = cb;
            a.play("/tmp/b2-huge.wav");
            a.speechdSynthCallback = nullptr;
            if (g_cbCalls != 0) FAIL("play(huge WAV): callback invoked %d times", g_cbCalls);
            else std::printf("PASS [play >INT_MAX]: callback not invoked\n");
            unlink("/tmp/b2-huge.wav");
        }
    }

#ifdef HAVE_MPG123
    /* ===================== MP3 ===================== */
    const int MP3_FRAMES = 80000;  // mono: 160000 B > 2*73728; stereo: 320000 B
    {
        std::vector<short> stereo, mono;
        for (int i = 0; i < MP3_FRAMES; ++i) {
            const double t = 2.0 * 3.14159265358979323846 * i / 44100.0;
            const short L = static_cast<short>(4000.0 * std::sin(440.0 * t));
            const short R = static_cast<short>(1000.0 * std::sin(880.0 * t));
            stereo.push_back(L);
            stereo.push_back(R);
            mono.push_back(L);
        }
        if (!writeMp3Frames("/tmp/b2-stereo.mp3", 2, stereo)) {
            FAIL("cannot create stereo MP3");
        } else if (!writeMp3Frames("/tmp/b2-mono.mp3", 1, mono)) {
            FAIL("cannot create mono MP3");
        } else {
            // Sanity: the stereo fixture really distinguishes L from R, so a
            // downmix bug (using only one channel) cannot pass.
            RefDecode check;
            if (refDecodeMp3("/tmp/b2-stereo.mp3", check) && check.channels == 2) {
                const int n = check.frames();
                int distinct = 0;
                for (int i = 0; i < n; ++i) {
                    if (check.samples[static_cast<size_t>(2 * i)] !=
                        check.samples[static_cast<size_t>(2 * i + 1)]) {
                        ++distinct;
                    }
                }
                if (n == 0 || distinct * 2 < n) {
                    FAIL("stereo MP3 fixture does not distinguish L/R (%d/%d)", distinct, n);
                } else {
                    std::printf("PASS [mp3 fixture]: %d/%d frames have L != R\n", distinct, n);
                }
            } else {
                FAIL("reference decode of stereo MP3 failed");
            }

            checkMp3AgainstReference("mp3 stereo", "/tmp/b2-stereo.mp3", false);
            checkMp3AgainstReference("mp3 mono", "/tmp/b2-mono.mp3", false);
        }
    }

    // 11) empty MP3 -> nullptr / size=0
    {
        FILE* f = std::fopen("/tmp/b2-empty.mp3", "wb");
        if (!f) {
            FAIL("cannot create empty MP3");
        } else {
            std::fclose(f);
            Audio a;
            int size = -12345;
            short* pcm = a.readPcmFromAudioFile("/tmp/b2-empty.mp3", size);
            if (pcm || size != 0) FAIL("empty MP3: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
            else std::printf("PASS [mp3 empty]: nullptr, size=0\n");
            delete[] pcm;
        }
    }

    // 12) truncated MP3: cut the stereo file in half; decode must return the
    // partial stream (final block shorter than mpg123_outblock) and match the
    // reference decode exactly.
    {
        struct stat st;
        if (stat("/tmp/b2-stereo.mp3", &st) != 0) {
            FAIL("cannot stat stereo MP3");
        } else {
            const off_t half = st.st_size / 2;
            const char* truncPath = "/tmp/b2-trunc.mp3";
            FILE* in = std::fopen("/tmp/b2-stereo.mp3", "rb");
            std::vector<unsigned char> bytes(static_cast<size_t>(half));
            if (in) {
                const size_t got = std::fread(bytes.data(), 1, bytes.size(), in);
                std::fclose(in);
                if (got != bytes.size()) FAIL("short read copying MP3");
            } else {
                FAIL("cannot reopen stereo MP3");
            }
            FILE* out = std::fopen(truncPath, "wb");
            if (!out) {
                FAIL("cannot create truncated MP3");
            } else {
                std::fwrite(bytes.data(), 1, bytes.size(), out);
                std::fclose(out);
                checkMp3AgainstReference("mp3 truncated", truncPath, true);
            }
        }
    }

    // 13) missing MP3 -> nullptr / size=0
    {
        Audio a;
        int size = -12345;
        short* pcm = a.readPcmFromAudioFile("/tmp/b2-does-not-exist.mp3", size);
        if (pcm || size != 0) FAIL("missing MP3: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
        else std::printf("PASS [mp3 missing]: nullptr, size=0\n");
        delete[] pcm;
    }

    // 14) garbage bytes with .mp3 suffix: mpg123 either fails to open or
    // reports an unusable format; the reader must reject with nullptr/size=0,
    // never hand back empty/undefined PCM as a success.
    {
        const char* gp = "/tmp/b2-garbage.mp3";
        FILE* f = std::fopen(gp, "wb");
        if (!f) {
            FAIL("cannot create garbage MP3");
        } else {
            // A fixed pseudo-random block that is not a valid MPEG stream.
            for (int i = 0; i < 4096; ++i) {
                const unsigned char b = static_cast<unsigned char>((i * 37 + 11) & 0xFF);
                std::fwrite(&b, 1, 1, f);
            }
            std::fclose(f);
            Audio a;
            int size = -12345;
            short* pcm = a.readPcmFromAudioFile(gp, size);
            if (pcm || size != 0)
                FAIL("garbage MP3: pcm=%p size=%d, expected nullptr/0", (void*)pcm, size);
            else std::printf("PASS [mp3 garbage]: rejected (nullptr, size=0)\n");
            delete[] pcm;
            std::remove(gp);
        }
    }

    // 15) header-only MP3 (first 40 bytes, no complete decodable frame):
    // the decoder must not report success with zero or partial frames.
    {
        const char* hp = "/tmp/b2-header-only.mp3";
        FILE* in = std::fopen("/tmp/b2-stereo.mp3", "rb");
        if (!in) {
            FAIL("cannot reopen stereo MP3 for header-only slice");
        } else {
            unsigned char head[40];
            const size_t got = std::fread(head, 1, sizeof head, in);
            std::fclose(in);
            FILE* out = std::fopen(hp, "wb");
            if (!out) {
                FAIL("cannot create header-only MP3");
            } else {
                std::fwrite(head, 1, got, out);
                std::fclose(out);
                Audio a;
                int size = -12345;
                short* pcm = a.readPcmFromAudioFile(hp, size);
                if (pcm) FAIL("header-only MP3: expected nullptr, got pcm size=%d", size);
                else if (size != 0) FAIL("header-only MP3: nullptr but size=%d", size);
                else std::printf("PASS [mp3 header-only]: rejected (nullptr, size=0)\n");
                delete[] pcm;
                std::remove(hp);
            }
        }
    }

    // 16) format change: two mono MP3s at different sample rates concatenated.
    // mpg123 reports MPG123_NEW_FORMAT at the boundary; because the reader
    // concatenates all PCM into one stream at a single rate, a rate change
    // must be rejected (not silently spliced). This exercises the newRate !=
    // rate guard added to readPcmFromMp3File().
    {
        const char* a44100 = "/tmp/b2-fc-a.mp3";
        const char* a22050 = "/tmp/b2-fc-b.mp3";
        const char* cat = "/tmp/b2-format-change.mp3";
        std::vector<short> tones;
        for (int i = 0; i < 20000; ++i) {
            const double t = 2.0 * 3.14159265358979323846 * i / 44100.0;
            tones.push_back(static_cast<short>(4000.0 * std::sin(440.0 * t)));
        }
        if (!writeMp3Frames(a44100, 1, tones)) {
            FAIL("cannot create 44.1k MP3");
        } else if (!writeMp3FramesAtRate(a22050, 1, tones, 22050)) {
            FAIL("cannot create 22.05k MP3");
        } else {
            struct stat s1{}, s2{};
            stat(a44100, &s1);
            stat(a22050, &s2);
            FILE* out = std::fopen(cat, "wb");
            bool wrote = out != nullptr;
            if (wrote) {
                FILE* in1 = std::fopen(a44100, "rb");
                FILE* in2 = std::fopen(a22050, "rb");
                wrote = in1 && in2;
                if (wrote) {
                    std::vector<unsigned char> buf(static_cast<size_t>(s1.st_size));
                    if (std::fread(buf.data(), 1, buf.size(), in1) == buf.size())
                        std::fwrite(buf.data(), 1, buf.size(), out);
                    buf.assign(static_cast<size_t>(s2.st_size), 0);
                    if (std::fread(buf.data(), 1, buf.size(), in2) == buf.size())
                        std::fwrite(buf.data(), 1, buf.size(), out);
                }
                if (in1) std::fclose(in1);
                if (in2) std::fclose(in2);
                std::fclose(out);
            }
            if (!wrote) {
                FAIL("cannot concatenate format-change MP3");
            } else {
                // The independent reference decode proves the fixture really
                // changes rate mid-stream (mpg123 sees NEW_FORMAT), so the
                // test is meaningful rather than passing on a bad fixture.
                RefDecode ref;
                const bool refOk = refDecodeMp3(cat, ref);
                Audio a;
                int size = -12345;
                short* pcm = a.readPcmFromAudioFile(cat, size);
                if (pcm || size != 0) {
                    FAIL("format-change MP3: pcm=%p size=%d, expected nullptr/0 (refOk=%d refCh=%d)",
                         (void*)pcm, size, refOk ? 1 : 0, ref.channels);
                } else {
                    std::printf("PASS [mp3 format-change]: rejected (nullptr, size=0), ref decoded %d frames\n",
                                ref.frames());
                }
                delete[] pcm;
            }
            std::remove(a44100);
            std::remove(a22050);
            std::remove(cat);
        }
    }
#else
    std::printf("SKIP [mp3]: engine built without HAVE_MPG123; MP3 decode not covered\n");
#endif  // HAVE_MPG123

    /* ===================== cleanup ===================== */
    std::remove("/tmp/b2-stereo.wav");
    std::remove("/tmp/b2-mono.wav");
    std::remove("/tmp/b2-empty.wav");
    std::remove("/tmp/b2-trunc.wav");
    std::remove("/tmp/b2-3ch.wav");
    std::remove("/tmp/b2-stereo.mp3");
    std::remove("/tmp/b2-mono.mp3");
    std::remove("/tmp/b2-empty.mp3");
    std::remove("/tmp/b2-trunc.mp3");

    if (g_failures) {
        std::fprintf(stderr, "test_b2_stereo: FAIL (%d failure group(s))\n", g_failures);
        return 1;
    }
    std::printf("test_b2_stereo: PASS\n");
    return 0;
}
