/* B2 repro/regression: stereo WAV must not overflow PCM buffers, and the
 * readPcmFromAudioFile() contract is mono frames (samples for Sonic/amplifyPcm).
 * Downmix of L=1000, R=3000 must yield 2000 per frame.
 * Also exercises Audio::play()'s SpeechdSynthCallback with frames=400, channels=2.
 */
#include <cstdio>
#include <cstring>
#include <vector>

#include <sndfile.h>

#include "audio.h"
#include "ekho_typedef.h"

using ekho::Audio;

static int g_cbFrames = -1, g_cbChannels = -1, g_cbBits = -1;
static std::vector<short> g_cbPcm;
static int cb(short* pcm, int frames, int bits, int channels, int samplerate, int event) {
    (void)samplerate; (void)event;
    g_cbFrames = frames; g_cbChannels = channels; g_cbBits = bits;
    g_cbPcm.assign(pcm, pcm + static_cast<size_t>(frames) * channels);
    return 0;
}

int main() {
    std::printf("B2: stereo downmix + play callback contract\n");
    std::fflush(stdout);
    const char* path = "/tmp/b2-stereo.wav";
    const int FRAMES = 400;

    SF_INFO si = {0};
    si.samplerate = 44100;
    si.channels = 2;
    si.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    SNDFILE* sf = sf_open(path, SFM_WRITE, &si);
    if (!sf) { std::fprintf(stderr, "FAIL: cannot create WAV\n"); return 1; }
    std::vector<short> data;
    for (int i = 0; i < FRAMES; ++i) {
        data.push_back(1000);  // left
        data.push_back(3000);  // right
    }
    if (sf_writef_short(sf, data.data(), FRAMES) != FRAMES) {
        sf_close(sf); std::fprintf(stderr, "FAIL: write WAV\n"); return 1;
    }
    sf_close(sf);

    // 1) readPcmFromAudioFile: mono-frame contract + downmix value
    Audio a;
    int size = -1;
    short* pcm = a.readPcmFromAudioFile(path, size);
    if (!pcm) { std::fprintf(stderr, "FAIL: no PCM\n"); return 1; }
    if (size != FRAMES) {
        std::fprintf(stderr, "FAIL: size=%d, expected %d mono frames\n", size, FRAMES);
        delete[] pcm; return 1;
    }
    for (int i = 0; i < size; ++i) {
        if (pcm[i] != 2000) {
            std::fprintf(stderr, "FAIL: downmix[%d]=%d expected 2000\n", i, pcm[i]);
            delete[] pcm; return 1;
        }
    }
    delete[] pcm;

    // 2) Audio::play: callback receives frames (not samples), interleaved stereo intact
    g_cbFrames = -1;
    a.speechdSynthCallback = cb;
    a.play(path);
    if (g_cbFrames != FRAMES || g_cbChannels != 2 || g_cbBits != 16) {
        std::fprintf(stderr, "FAIL: callback frames=%d channels=%d bits=%d, expected %d/2/16\n",
                     g_cbFrames, g_cbChannels, g_cbBits, FRAMES);
        return 1;
    }
    if (g_cbPcm.size() != static_cast<size_t>(FRAMES) * 2 ||
        g_cbPcm[0] != 1000 || g_cbPcm[1] != 3000) {
        std::fprintf(stderr, "FAIL: callback PCM shape/values wrong\n");
        return 1;
    }
    std::printf("PASS: size=%d downmix=2000, play callback frames=%d channels=%d\n",
                size, g_cbFrames, g_cbChannels);
    return 0;
}
