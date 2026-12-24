/***************************************************************************
 * Copyright (C) 2008-2026 by Cameron Wong                                 *
 * name in passport: HUANG GUANNENG                                        *
 * email: hgneng at gmail.com                                              *
 * website: https://eguidedog.net                                          *
 *                                                                         *
 * This program is free software; you can redistribute it and/or           *
 * modify it under the terms of the GNU General Public License             *
 * as published by the Free Software Foundation; either version 2          *
 * of the License, or any later version.                                   *
 *                                                                         *
 * This program is distributed in the hope that it will be useful,         *
 * but WITHOUT ANY WARRANTY; without even the implied warranty of          *
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the           *
 * GNU General Public License for more details.                            *
 *                                                                         *
 * You should have received a copy of the GNU General Public License       *
 * along with this program; if not, write to the Free Software             *
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston,              *
 * MA  02110-1301, USA.                                                    *
 **************************************************************************/

#include <iostream>
#include <climits>
#include <limits>
#include <new>       // bad_alloc via new
#include <stdexcept> // length_error
#include <vector>
#include <cstring>
#include <string>
#include <stdlib.h>
#include <sndfile.h>
#include <pthread.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include "audio.h"
#include "ekho_impl.h"

#ifdef HAVE_MPG123
#include <mpg123.h>
#include <out123.h>
#endif


using namespace std;

namespace ekho {
string Audio::tempDirectory = "";
bool Audio::debug = false;

Audio::Audio(void) {
  this->pitchDelta = 0;
  this->volumeDelta = 0;
  this->rateDelta = 0;
  this->tempoDelta = 0;
  this->sampleRate = 0; // Ekho voice source sample rate
  this->currentSampleRate = 0; // sonic processing sample (change for espeak)
  this->outputSampleRate = 0; // for readShortFrames
  this->channels = 1;
  this->inputChannels = 1;
  this->speechdSynthCallback = nullptr;
  this->hasProcessorInited = false;
  this->pcmFrameBuffer = nullptr;
  this->pcmFrameMaxSize = 0;
  this->pcmFrameCurrentSize = 0;

#ifdef HAVE_SONIC
  this->processorStream = nullptr;
#endif

#ifdef HAVE_MPG123
  this->mpg123Handle = nullptr;
#endif

}

Audio::~Audio(void) {
#ifdef HAVE_SONIC
  if (this->processorStream) {
    sonicDestroyStream(this->processorStream);
    this->processorStream = 0;
  }
#endif

#ifdef HAVE_MPG123
  if (this->mpg123Handle) {
    mpg123_delete(this->mpg123Handle);
    mpg123_exit();
    this->mpg123Handle = nullptr;
  }
#endif
}

void Audio::initProcessor() {
  if (this->outputSampleRate == 0) {
    cerr << "Audio::initProcessor: Fail! You should setSampleRate first." << endl;
    return;
  }

  this->initProcessor(this->outputSampleRate, this->channels);
}

void Audio::initProcessor(int samplerate, int channels) {
  if (Audio::debug) {
    cerr << "[" << pthread_self() << "] Audio::initProcessor: " << samplerate << endl;
  }

  this->outputSampleRate = samplerate;
  this->channels = channels;

#ifdef HAVE_SONIC
  this->processorStream = sonicCreateStream(samplerate, 1);
  sonicSetQuality(this->processorStream, 1); // high quality but slower
  this->pcmFrameBuffer = (short*)malloc(20480 * sizeof(short));
  this->pcmFrameMaxSize = 20480;
#endif

  if (this->outputSampleRate != this->sampleRate) {
    this->setPitchFloat(1);
    this->setTempoFloat(1);
  }

  this->hasProcessorInited = true;
}

void Audio::destroyProcessor() {
#ifdef HAVE_SONIC
  if (this->processorStream) {
    sonicDestroyStream(this->processorStream);
    this->processorStream = 0;
  }
  this->pcmFrameMaxSize = 0;
  this->pcmFrameCurrentSize = 0;
  free(this->pcmFrameBuffer);
  this->pcmFrameBuffer = nullptr;
#endif
}

void Audio::resetProcessor() {
#ifdef HAVE_SONIC
  if (this->processorStream) {
    sonicResetStream(this->processorStream);
  }
#endif
}


int Audio::setTempo(int delta) {
#if 1
  if (delta < -50) {
    cerr << "Audio::setTempo out of range: " << delta << endl;
    delta = -50;
  }

  if (delta > 300) {
    cerr << "Audio::setTempo out of range: " << delta << endl;
    delta = 300;
  }

  this->setTempoFloat((float)(100 + delta) / 100);
  this->tempoDelta = delta;
#endif

  return this->tempoDelta;
}

// 1 means no change. 2 means double speed
void Audio::setTempoFloat(float factor) {
  /*
  if (!this->processorStream) {
    cerr << "Audio::processorStream not init" << endl;
  }*/

  float finalFactor = factor * this->sampleRate / this->outputSampleRate;

  if (Audio::debug) {
    cerr << "Audio::setTempoFloat: " << factor <<
      ", finalFactor=" << finalFactor << endl;
  }


#ifdef HAVE_SONIC
  sonicSetSpeed(this->processorStream, finalFactor);
#endif
}

// 1 means no change. 2 means double high pitch
void Audio::setPitchFloat(float factor) {
#ifdef HAVE_SONIC
  if (!this->processorStream) {
    cerr << "Audio::processorStream not init" << endl;
    return;
  }

  float finalFactor = factor * this->sampleRate / this->outputSampleRate;

  if (Audio::debug) {
    cerr << "Audio::setPitchFloat: " << factor <<
        ", finalFactor=" << finalFactor <<
        ", sampleRate=" << this->sampleRate <<
        ", outputSampleRate=" << this->outputSampleRate <<
        endl;
  }

  sonicSetPitch(this->processorStream, finalFactor);
#endif
}

// 设置（英语）输入源的sample rate，sonic需要调整当前PCM流的语速，
// 让后来不同的sample rate PCM流和之前的语速一致
int Audio::setSampleRate(int rate) {
  float r = (float)rate / this->outputSampleRate;
  if (Audio::debug) {
    cerr << "Audio::setSampleRate: " << rate <<
        ", outputSampleRate: " << this->outputSampleRate <<
        ", sampleRate: " << this->sampleRate <<
        ", target rate: " << r << endl;
  }

  //flushFrames();
  //sonicSetRate(this->processorStream, r);
#ifdef HAVE_SONIC
  sonicSetRate(this->processorStream, (float)rate / this->sampleRate);
  this->currentSampleRate = rate;
#endif
  return rate;
}

void Audio::setInputSampleRate(int rate) {
  this->sampleRate = rate;
  if (this->outputSampleRate == 0) {
    this->outputSampleRate = rate;
  }
}

// The voice pack's own layout. Only the channel count of the *input* is needed:
// the pack is mono, and the output may be upmixed in readShortFrames().
void Audio::setInputChannels(int channels) {
  this->inputChannels = channels > 0 ? channels : 1;
}

void Audio::setOutputSampleRate(int rate) {
  if (Audio::debug) {
    cerr << "Audio::setOutputSampleRate: " << rate << endl;
  }

  if (rate <= 0 || rate == this->outputSampleRate) {
    return;
  }

  // The processor (sonic) is created at outputSampleRate, and its pitch/tempo
  // factors are computed as factor * sampleRate / outputSampleRate. Setting the
  // member alone therefore only relabels the output: an *already initialised*
  // stream keeps resampling to the old rate while the WAV header or
  // Content-Type claims the new one. Callers that know the rate up front (the
  // CLI) call this before setVoice() and never take the rebuild path below.
  bool rebuild = this->hasProcessorInited;

  this->outputSampleRate = rate;

  if (rebuild) {
    // Rebuild the processor at the new rate, then put back everything
    // initProcessor() resets. The deltas are the caller-visible state
    // (setTempo/setPitch/setRate/setVolume store them), and re-applying a delta
    // of 0 is not a no-op: the float setters fold in the *new*
    // sampleRate/outputSampleRate ratio, which is exactly the compensation a
    // fresh initProcessor() would have installed.
    this->destroyProcessor();
    this->initProcessor();
    this->setTempo(this->tempoDelta);
    this->setPitch(this->pitchDelta);
    this->setRate(this->rateDelta);
    this->setVolume(this->volumeDelta);
  }
}

void Audio::setChannels(int channels) {
  if (Audio::debug) {
    cerr << "Audio::setChannels: " << channels << endl;
  }

  this->channels = channels;
}

int Audio::setPitch(int delta) {
  /*
  if (!hasProcessorInited) {
    cerr << "Audio processor has not initialized." << endl;
    return 0;
  }*/

  if (Audio::debug) {
    cerr << "Audio::setPitch: " << delta << endl;
  }

  if (delta < -100) {
    delta = -100;
  }
  if (delta > 100) {
    delta = 100;
  }
  this->pitchDelta = delta;

#if 1
  if (delta < 0) {
    this->setPitchFloat(((float)delta / 2 + 100) / 100);
  } else {
    this->setPitchFloat((float)(100 + delta) / 100);
  }
#endif

  return this->pitchDelta;
}

int Audio::setVolume(int delta) {
  /*
  if (!hasProcessorInited) {
    cerr << "Audio processor has not initialized." << endl;
    return 0;
  }*/

  if (delta >= -100 && delta <= 100) {
#ifdef HAVE_SONIC
    this->volumeDelta = delta;
    // @TODO: Using sonic's setVolume doesn't work. Don't know why...
    if (this->processorStream) {
      sonicSetVolume(this->processorStream, (float)(100 + delta) / 100);
    }
#endif
  }

  return this->volumeDelta;
}

int Audio::setRate(int delta) {
  if (Audio::debug) {
    cerr << "Audio::setRate: " << delta << endl;
  }

#ifdef HAVE_SONIC
  if (this->processorStream) {
    sonicSetRate(this->processorStream, (float)(100 + delta) / 100);
  }
  this->rateDelta = delta;
#endif

  return this->rateDelta;
}

int Audio::readShortFrames(short buffer[], int size) {
#ifdef HAVE_SONIC
  if (!this->processorStream) {
    cerr << "processorStream not initialized" << endl;
    return 0;
  }
  // sonic会自动剪去一些空白的frame?

  if (this->channels == 2) {
    int monoSize = sonicReadShortFromStream(this->processorStream, buffer, size / 2);
    // Expand mono to interleaved stereo back to front, so the mono sample at
    // index i is read before it is overwritten. The loop must start at
    // monoSize - 1: starting at monoSize used to write buffer[2*monoSize] and
    // buffer[2*monoSize+1], one frame past the data sonic just returned, and
    // with a full read (monoSize == size/2) those two shorts land past the end
    // of the caller's buffer -- a two-short heap overflow. The extra frame was
    // never part of the returned count, so nothing it wrote ever reached a
    // file; the audio is unchanged, only the write goes away.
    for (int i = monoSize - 1; i >= 0; i--) {
      buffer[i + i + 1] = buffer[i];
      buffer[i + i] = buffer[i];
    }
    return monoSize + monoSize;
  } else {
    // mono
    return sonicReadShortFromStream(this->processorStream, buffer, size);
  }
  if (size > this->pcmFrameCurrentSize) {
    size = this->pcmFrameCurrentSize;
  }
  //cerr << "readShortFrames: " << size << endl;
  memcpy(buffer, this->pcmFrameBuffer, size * sizeof(short));
  this->pcmFrameCurrentSize -= size;
  if (this->pcmFrameCurrentSize > 0) {
    memmove(this->pcmFrameBuffer, this->pcmFrameBuffer + size,
      this->pcmFrameCurrentSize * sizeof(short));
  }
  return size;
#endif

  return 0;
}

int Audio::writeShortFrames(short buffer[], int size) {
#ifdef HAVE_SONIC
  if (!this->processorStream) {
    cerr << "processorStream not initialized" << endl;
    return 0;
  }

  return sonicWriteShortToStream(this->processorStream, buffer, size);
  while (this->pcmFrameCurrentSize + size > this->pcmFrameMaxSize) {
    this->pcmFrameMaxSize *= 2;
    this->pcmFrameBuffer = (short*)realloc(this->pcmFrameBuffer,
      this->pcmFrameMaxSize * sizeof(short));
  }

  memcpy(this->pcmFrameBuffer + this->pcmFrameCurrentSize, buffer,
    size * sizeof(short));
  this->pcmFrameCurrentSize += size;
  return size;
#endif
}

void Audio::flushFrames() {
#ifdef HAVE_SONIC
  if (!this->processorStream) {
    cerr << "processorStream not initialized" << endl;
    return;
  }
  sonicFlushStream(this->processorStream);
#endif
}

void Audio::play(const string& path) {
  //cerr << "Audio::play:" << path << endl;

  SF_INFO sfinfo;
  SNDFILE *sndfile = sf_open(path.c_str(), SFM_READ, &sfinfo);
  if (!sndfile) {
    return;
  }

  if (sfinfo.frames <= 0) {
    sf_close(sndfile);
    return;
  }

  // sf_readf_short() reads frames; each frame holds sfinfo.channels samples.
  // Allocate by samples (frames * channels) to avoid the stereo 2x overflow.
  // SpeechdSynthCallback's second arg is a FRAME count (ekho_typedef.h:50),
  // not a sample count, so pass framesRead.
  const sf_count_t frames = sfinfo.frames;
  const int channels = sfinfo.channels;
  if (channels <= 0 || frames > INT_MAX / channels) {
    sf_close(sndfile);
    return;
  }
  const size_t samples = static_cast<size_t>(frames) * channels;
  short *pcm = nullptr;
  try {
    pcm = new short[samples];
  } catch (const std::exception&) {
    // A huge declared frame count can throw length_error/bad_alloc. play() has
    // no error return, so the safe behaviour is to invoke no callback and free
    // the file handle, rather than let the exception escape.
    cerr << "Allocation failed for " << path << endl;
    sf_close(sndfile);
    return;
  }
  sf_count_t framesRead = sf_readf_short(sndfile, pcm, frames);

  if (this->speechdSynthCallback && framesRead > 0) {
    speechdSynthCallback(pcm, static_cast<int>(framesRead), 16, channels,
                         sfinfo.samplerate, 0);
  }

  delete[] pcm;
  pcm = nullptr;
  sf_close(sndfile);
}

std::string Audio::getTempDir()
{
#if 1
    const char* env_tmpdir = std::getenv("TMPDIR");
    std::string temp_path;
    if (env_tmpdir != nullptr && strlen(env_tmpdir) > 0) {
        temp_path = env_tmpdir;
        if (temp_path.back() != '/') {
            temp_path += '/';
        }
        struct stat stat_buf{};
        if (stat(temp_path.c_str(), &stat_buf) != 0 || !S_ISDIR(stat_buf.st_mode)) {
            temp_path = "/tmp/";
        }
    } else {
        temp_path = "/tmp/";
    }
    return temp_path;
#endif
}

// generate temp filename
// to be improve...
string Audio::genTempFilename() {
  // Atomically create a unique temp file. A static counter + PID is not safe:
  // the counter is a data race under threads, and PIDs are reused. mkstemp()
  // creates the file with O_EXCL and 0600 permissions before returning its
  // name, so concurrent processes/threads cannot collide.
  string dir = Audio::tempDirectory.empty()
      ? Audio::getTempDir()
      : Audio::tempDirectory;
  if (dir.empty()) {
    cerr << "Audio::genTempFilename: no temp directory" << endl;
    return "";
  }
  if (dir.back() != '/') dir += '/';
  string pattern = dir + "ekhoXXXXXX";
  std::vector<char> buf(pattern.begin(), pattern.end());
  buf.push_back('\0');

  int fd = mkstemp(buf.data());
  if (fd == -1) {
    cerr << "Audio::genTempFilename: mkstemp failed: " << strerror(errno) << endl;
    return "";
  }
  close(fd);
  return string(buf.data());
}

void Audio::setTempDirectory(string dir) {
  Audio::tempDirectory = dir;
  struct stat st;
  if (stat(dir.c_str(), &st) == 0) {
    if ((st.st_mode & S_IFDIR) != 0) {
    }
  } else {
    const int dir_err = mkdir(dir.c_str(), S_IRWXU | S_IRWXG | S_IROTH | S_IXOTH);
#if 1
    if (-1 == dir_err) {
      cerr << "Error creating directory: %s" << dir.c_str() << endl;
    }
#endif
  }
}

// It's caller's responsibility to delete return short space
short* Audio::readPcmFromAudioFile(string filepath, int& size) {
  if (filepath.empty()) {
    cerr << "Audio::readPcmFromAudioFile: empty filepath" << endl;
    size = 0;
    return nullptr;
  }

  // libsndfile here cannot read MP3, so MP3 files take the mpg123 path.
  // Detect them by the ".mp3" suffix — not by the last character: after E1,
  // genTempFilename() returns mkstemp names ("ekhoXXXXXX") whose random last
  // char can be '3' (~1/62), which used to misroute a temporary WAV to the
  // MP3 decoder and silently return nullptr.
  const string mp3Suffix(".mp3");
  if (filepath.size() >= mp3Suffix.size() &&
      filepath.compare(filepath.size() - mp3Suffix.size(), mp3Suffix.size(),
                       mp3Suffix) == 0) {
    return this->readPcmFromMp3File(filepath, size);
  }

  SF_INFO sfinfo = {0};
  SNDFILE* sndfile = sf_open(filepath.c_str(), SFM_READ, &sfinfo);
  if (!sndfile) {
    cerr << "Fail to open " << filepath << endl;
    size = 0;
    return nullptr;
  }

  if (sfinfo.frames <= 0) {
    cerr << filepath << " is empty." << endl;
    sf_close(sndfile);
    size = 0;
    return nullptr;
  }

  // Ekho's Sonic pipeline is mono (sonicCreateStream(samplerate, 1)) and
  // both amplifyPcm() and SynthCallback count mono frames/samples. Read
  // into a frames*channels buffer, then downmix to mono. Mono input is
  // returned byte-for-byte unchanged.
  const int channels = sfinfo.channels;
  if (channels < 1 || channels > 2 || sfinfo.frames > INT_MAX) {
    cerr << "Unsupported channel count or size in " << filepath << endl;
    sf_close(sndfile);
    size = 0;
    return nullptr;
  }
  const int frames = static_cast<int>(sfinfo.frames);
  // Guard the frames * channels product against size_t overflow before
  // allocating: on a 32-bit size_t, INT_MAX frames * 2 channels wraps to a
  // small count and the buffer would be undersized for sf_readf_short().
  const size_t maxSamples =
      std::numeric_limits<size_t>::max() / sizeof(short) /
      static_cast<size_t>(channels);
  if (static_cast<size_t>(frames) > maxSamples) {
    cerr << "Audio size overflow in " << filepath << endl;
    sf_close(sndfile);
    size = 0;
    return nullptr;
  }
  const size_t interleavedSamples = static_cast<size_t>(frames) * channels;
  std::vector<short> interleaved;
  try {
    interleaved.resize(interleavedSamples);
  } catch (const std::exception&) {
    // A huge declared frame count can throw length_error/bad_alloc here;
    // per the API contract report failure as nullptr with size = 0 rather
    // than letting the exception escape the reader.
    cerr << "Allocation failed for " << filepath << endl;
    sf_close(sndfile);
    size = 0;
    return nullptr;
  }
  const sf_count_t framesRead = sf_readf_short(sndfile, interleaved.data(), frames);
  sf_close(sndfile);
  if (framesRead <= 0) {
    size = 0;
    return nullptr;
  }
  size = static_cast<int>(framesRead);
  short* pcm = nullptr;
  try {
    pcm = new short[size];
  } catch (const std::exception&) {
    cerr << "Allocation failed for " << filepath << endl;
    size = 0;
    return nullptr;
  }
  if (channels == 1) {
    memcpy(pcm, interleaved.data(), size * sizeof(short));
  } else {
    for (int i = 0; i < size; ++i) {
      int sum = static_cast<int>(interleaved[2 * i]) +
                static_cast<int>(interleaved[2 * i + 1]);
      pcm[i] = static_cast<short>(sum / 2);
    }
  }
  return pcm;
}

void Audio::initMp3Processor() {
#ifdef HAVE_MPG123
  if (!mpg123Handle) {
    mpg123_init();
    int err;
    this->mpg123Handle = mpg123_new(nullptr, &err);
  }
#endif
}

// It's caller's responsibility to delete return short space
short* Audio::amplifyPcm(short* pcm, int size, float rate) {
  short* amplifiedPcm = new short[size];
  for (int i = 0; i < size; i++) {
    int sample = (int)pcm[i] * rate;

    if (sample > 32767) {
      cerr << "[Warning] Audio::amplifyPcm(" << pcm[i] << "," << rate << ") overflow, try to lower the amplify rate: " << sample << endl;
      sample = 32767;
    }

    if (sample < -32768) {
      cerr << "[Warning] Audio::amplifyPcm(" << pcm[i] << "," << rate << ") overflow, try to lower the amplify rate: " << sample << endl;
      sample = -32768;
    }

    amplifiedPcm[i] = (short)sample;
  }

  return amplifiedPcm;
}

// It's caller's responsibility to delete return short space
short* Audio::readPcmFromMp3File(string filepath, int& size) {
#ifdef HAVE_MPG123
  size = 0;
  this->initMp3Processor();
  if (!this->mpg123Handle) {
    return nullptr;
  }
  if (mpg123_open(this->mpg123Handle, filepath.c_str()) != MPG123_OK) {
    cerr << "Fail to open MP3 file " << filepath << endl;
    return nullptr;
  }

  long rate = 0;
  int channels = 0;
  int encoding = 0;
  if (mpg123_getformat(this->mpg123Handle, &rate, &channels, &encoding) != MPG123_OK ||
      channels < 1 || channels > 2 || encoding != MPG123_ENC_SIGNED_16) {
    cerr << "Unsupported MP3 format in " << filepath << " (channels=" << channels
         << ", encoding=" << encoding << ")" << endl;
    mpg123_close(this->mpg123Handle);
    return nullptr;
  }

  // Decode every block into an accumulating buffer, in order: mpg123_read()
  // can return partial blocks (the last one, and at format changes), so each
  // read must be appended at the current end — never at a fixed offset.
  const size_t frameBytes = sizeof(short) * static_cast<size_t>(channels);
  const size_t blockSize = mpg123_outblock(this->mpg123Handle);
  if (blockSize == 0 || blockSize < frameBytes) {
    // No usable output block means we cannot drive the loop; report failure.
    cerr << "Invalid mpg123 outblock in " << filepath << endl;
    mpg123_close(this->mpg123Handle);
    return nullptr;
  }
  std::vector<unsigned char> block(blockSize);
  std::vector<unsigned char> buffer;
  bool failed = false;
  bool completed = false;  // set only on MPG123_DONE (a clean end of stream)

  for (;;) {
    size_t readBytes = 0;
    int ret = mpg123_read(this->mpg123Handle, block.data(), blockSize, &readBytes);
    // readBytes must never exceed the buffer we handed mpg123; if it did,
    // the append would be out of bounds and the frame alignment is bogus.
    if (readBytes > blockSize) {
      cerr << "mpg123_read overran block in " << filepath << endl;
      failed = true;
      break;
    }
    if (readBytes > 0) {
      // Overflow-checked add before comparing against the int size contract.
      if (readBytes > std::numeric_limits<size_t>::max() - buffer.size()) {
        cerr << "MP3 decode overflow: " << filepath << endl;
        failed = true;
        break;
      }
      const size_t newBytes = buffer.size() + readBytes;
      if (newBytes / frameBytes > static_cast<size_t>(INT_MAX)) {
        cerr << "MP3 file too large: " << filepath << endl;
        failed = true;
        break;
      }
      buffer.insert(buffer.end(), block.begin(), block.begin() + readBytes);
    }
    if (ret == MPG123_DONE) {
      // Normal end of stream: the accumulated data is a complete result.
      completed = true;
      break;
    }
    if (ret == MPG123_NEW_FORMAT) {
      // mpg123 reports a mid-stream format switch. The mono-frame contract
      // below concatenates every block into one stream at one sample rate,
      // so only accept a switch that keeps rate, channels and encoding
      // identical — otherwise we would splice incompatible PCM together.
      long newRate = 0;
      int newChannels = 0;
      int newEncoding = 0;
      if (mpg123_getformat(this->mpg123Handle, &newRate, &newChannels, &newEncoding) != MPG123_OK ||
          newRate != rate || newChannels != channels || newEncoding != encoding) {
        cerr << "Unsupported MP3 format change in " << filepath << endl;
        failed = true;
        break;
      }
      continue;
    }
    if (ret != MPG123_OK) {
      cerr << "Fail to read MP3 file " << filepath << " (ret=" << ret << ")" << endl;
      failed = true;
      break;
    }
    // ret == MPG123_OK with no progress: the stream is neither done nor
    // advancing. Without a guard this would spin forever; with an unconditional
    // break it would silently hand back a truncated stream as if complete.
    // Treat it as an incomplete decode.
    if (readBytes == 0) {
      cerr << "MPG123_OK without progress in " << filepath << endl;
      failed = true;
      break;
    }
  }
  mpg123_close(this->mpg123Handle);
  if (failed || !completed) {
    return nullptr;
  }
  if (buffer.size() % frameBytes != 0) {
    cerr << "Truncated MP3 frame in " << filepath << endl;
    return nullptr;
  }

  // Match the mono-frame contract of readPcmFromAudioFile() by downmixing.
  const size_t frames = buffer.size() / frameBytes;
  if (frames == 0 || frames > static_cast<size_t>(INT_MAX)) {
    // Empty input is the same error as an empty WAV: nullptr with size 0.
    return nullptr;
  }
  // Access the decoded bytes as short samples through std::vector<short>,
  // not by reinterpret_cast of the byte buffer (which may be only 1-byte
  // aligned and whose element type the byte vector does not own).
  std::vector<short> interleaved;
  short* mono = nullptr;
  try {
    interleaved.resize(frames * static_cast<size_t>(channels));
    mono = new short[frames];
  } catch (const std::exception&) {
    cerr << "Allocation failed for MP3 " << filepath << endl;
    return nullptr;
  }
  memcpy(interleaved.data(), buffer.data(), buffer.size());
  if (channels == 1) {
    memcpy(mono, interleaved.data(), frames * sizeof(short));
  } else {
    for (size_t i = 0; i < frames; ++i) {
      int sum = static_cast<int>(interleaved[2 * i]) +
                static_cast<int>(interleaved[2 * i + 1]);
      mono[i] = static_cast<short>(sum / 2);
    }
  }
  size = static_cast<int>(frames);
  return mono;
#else
  size = 0;
  return nullptr;
#endif
}

int EkhoImpl::saveWav(string text, string filename) {
  initEnglish();
  if (EkhoImpl::mDebug) {
    cerr << "Writting WAV file " << filename << " ..." << endl;
  }

  // open record file
  SF_INFO sfinfo;
  memcpy(&sfinfo, &mDict.mSfinfo, sizeof(SF_INFO));
  sfinfo.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
  sfinfo.samplerate = this->audio->outputSampleRate;
  sfinfo.channels = this->audio->channels;

  if (EkhoImpl::mDebug) {
    cerr << "sfinfo format: samplerate=" << sfinfo.samplerate
         << ", channel=" << sfinfo.channels;
    cerr.setf(ios::hex);
    cerr << ", format=" << sfinfo.format << endl;
    cerr.unsetf(ios::hex);
  }
  mSndFile = sf_open(filename.c_str(), SFM_WRITE, &sfinfo);
  if (!mSndFile) {
    cerr << "Fail to open file " << filename << " at " << __LINE__ << endl;
  }

  synth2(text, writePcm);
  finishWritePcm();

  // close record file
  sf_close(mSndFile);
  mSndFile = nullptr;

  if (EkhoImpl::mDebug) cerr << "Finish writting WAV file " << filename << endl;

  return 0;
}

int EkhoImpl::saveOgg(string text, string filename) {
  initEnglish();
  if (EkhoImpl::mDebug) {
    cerr << "Writting OGG file " << filename << " ..." << endl;
  }

  // open record file
  SF_INFO sfinfo;
  memcpy(&sfinfo, &mDict.mSfinfo, sizeof(SF_INFO));
  sfinfo.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
  // Same as saveWav(): the encoder has to be told the format writePcm() will
  // actually feed it, not the voice pack's layout. The pack is 44.1 kHz mono;
  // the output defaults to 48 kHz stereo.
  sfinfo.samplerate = this->audio->outputSampleRate;
  sfinfo.channels = this->audio->channels;
  if (EkhoImpl::mDebug) {
    cerr << "sfinfo format: samplerate=" << sfinfo.samplerate
         << ", channel=" << sfinfo.channels;
    cerr.setf(ios::hex);
    cerr << ", format=" << sfinfo.format << endl;
    cerr.unsetf(ios::hex);
  }
  mSndFile = sf_open(filename.c_str(), SFM_WRITE, &sfinfo);
  if (!mSndFile) {
    cerr << "Fail to open file " << filename << " at " << __LINE__ << endl;
    cerr << "error code: " << sf_error(0) << endl;
    cerr << "error: " << sf_strerror(0) << endl;
  }

  synth2(text, writePcm);
  finishWritePcm();

  // close record file
  sf_close(mSndFile);
  mSndFile = nullptr;

  if (EkhoImpl::mDebug) {
    cerr << "Finish writting WAV file " << filename << " ..." << endl;
  }
  return 0;
}

}