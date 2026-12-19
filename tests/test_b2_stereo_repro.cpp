/* B2-2 repro: readPcmFromAudioFile() allocates frames samples but libsndfile
 * writes frames*channels for stereo -> heap-buffer-overflow (ASan). Also the
 * `size` out-param is frames, while callers treat it as sample count.
 * Failure mode: stereo WAV -> ASan reports WRITE of size 2 past the buffer.
 */
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <sndfile.h>

#include "audio.h"

using ekho::Audio;

int main() {
    std::printf("B2-2: stereo WAV must not overflow the PCM buffer\n");
    std::fflush(stdout);

    const char* path = "/tmp/b2-stereo.wav";
    SF_INFO si = {0};
    si.samplerate = 44100;
    si.channels = 2;             // stereo: the trigger
    si.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    SNDFILE* sf = sf_open(path, SFM_WRITE, &si);
    if (!sf) { std::fprintf(stderr, "FAIL: cannot create WAV\n"); return 1; }
    std::vector<short> data(400 * 2, 1234);
    if (sf_writef_short(sf, data.data(), 400) != 400) {
        std::fprintf(stderr, "FAIL: write WAV\n"); sf_close(sf); return 1;
    }
    sf_close(sf);

    Audio a;
    int size = -1;
    short* pcm = a.readPcmFromAudioFile(path, size);
    if (!pcm) { std::fprintf(stderr, "FAIL: no PCM\n"); return 1; }
    // If ASan is active, the overflow was already caught above. Without ASan,
    // assert the size contract: callers treat `size` as sample count.
    if (size != 400 * 2) {
        std::fprintf(stderr, "FAIL: size=%d, expected %d samples (frames*channels)\n",
                     size, 400 * 2);
        delete[] pcm;
        return 1;
    }
    delete[] pcm;
    std::printf("PASS: size=%d, no overflow\n", size);
    return 0;
}
