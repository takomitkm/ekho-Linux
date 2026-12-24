/***************************************************************************
 * Copyright (C) 2008-2026 by Cameron Wong                                 *
 * name in passport: HUANG GUANNENG                                        *
 * email: hgneng at gmail.com                                              *
 * website: https://eguidedog.net                                       *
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
#ifndef EKHO_IMPL_H
#define EKHO_IMPL_H

#include <pthread.h>
#include <semaphore.h>
#include <sndfile.h>
#include <queue>
#include "config.h"
#include "ekho_dict.h"
#include "ekho_typedef.h"
#include "audio.h"


using namespace std;

namespace ekho {

typedef struct {
  string text;
  void (*pCallback)(void*);
  void* pCallbackArgs;
} SpeechOrder;

typedef int(SynthCallback)(short* pcm, int frames, void* arg, OverlapType type);

class EkhoImpl {
 public:
  const static int BUFFER_SIZE = 8192;
  const static int PENDING_PCM_FRAMES = 37192;  // 25000(fullpause) + 8192
  const static int MAX_CLIENTS = 100;
  Dict mDict;
  int mPort;
  bool supportSsml;
  bool mSpeakIsolatedPunctuation;
  bool mIsMale;
  int mOverlap;
  Audio* audio;
  static EkhoImpl* gEkho;
  bool isEspeakInited;

  static SpeechdSynthCallback* speechdSynthCallback;
  void setSpeechdSynthCallback(SpeechdSynthCallback* callback);

  static bool mDebug;

  static void debug(bool flag = true) {
    mDebug = flag;
    Dict::mDebug = flag;
    Audio::debug = flag;
  };

  EkhoImpl(void);
  EkhoImpl(string voice);

  /* Destructor.
  */
  ~EkhoImpl(void);

  int initSound(void);

  /* Set voice
   * voice is the name of voice, which is a directory name under
   * ekho-data and should be begun with jyutping-, pinyin- or
   * hangul-. Cantonese, Mandarin, Korean are alias to jyutping,
   * pinyin, hangul.
   */
  int setVoice(string voice);
  /* Get current voice */
  string getVoice(void);

  /* Speak text
   * text should be in UTF-8 format
   * it will launch a new thread and return immediately
   */
  int speak(string text, void (*pCallback)(void*) = nullptr,
            void* pCallbackArgs = nullptr);

  void sing(string filepath);

  /* Clear speech queue before speak text
   * text should be in UTF-8 format
   * it will launch a new thread and return immediately
   */
  int stopAndSpeak(string text, void (*pCallback)(void*) = nullptr,
                   void* pCallbackArgs = nullptr);

  /* Synth speech
   * callback will be called time from time when buffer is ready
   */
  // 这里返回给callback的pcm未经speed和pitch的调整
  int synth2(string text, SynthCallback* callback, void* userdata = 0);

  /* Decode the single UTF-8 code point that fills `text` for the isolated
   * punctuation check in synth2(). Returns true only when the whole string is
   * one valid code point; on any utf8cpp error it logs and returns false with
   * code reset to 0, so the caller leaves the text untouched.
   */
  static bool decodeSingleUtf8CodePoint(const string& text, int& code);

  short* synth3(string text, int& pcmSize);

  /* no pause is allowed
   * it will return after all sound is played
   */
  int blockSpeak(string text);

  /* play audio file with external player */
  int play(string file);

  /* output text to WAVE file */
  int saveWav(string text, string filename);

  /* output to OGG file */
  int saveOgg(string text, string filename);

  /* output to MP3 file */
  int saveMp3(string text, string filename);

  /* Pause speaking */
  int pause(void);

  /* Resume speaking */
  int resume(void);

  /* Stop speaking */
  int stop(void);

  /* start TTS server */
  int startServer(int port);

  /* request wave from Ekho TTS server */
  int request(string ip, int port, Command cmd, string text, string outfile);

  inline void setSpeakIsolatedPunctuation(bool b = true) {
    mSpeakIsolatedPunctuation = b;
  }
  inline bool getSpeakIsolatedPunctuation() {
    return mSpeakIsolatedPunctuation;
  }

  /* Set tempo delta
   * Parameter:
   *    tempo_delta (-50 .. 100, in percent)
   *    If input out of range, tempo_delta will restore to 0
   */
  void setSpeed(int tempo_delta);
  int getSpeed(void) { return this->tempoDelta + 30 /* @TODO: 30 is for bd voice?? */; }
  /* Set the English speaking rate.
   * Parameter:
   *    delta -- percentage on the rate in effect (see english.cpp for the base,
   *             which EKHO_ESPEAK_RATE can set; the default is 100 wpm)
   * The resulting rate is clamped into espeak's documented 80 .. 450 wpm and a
   * clamp is reported on stderr. The delta is remembered even if espeak has not
   * been initialised yet; initEnglish() applies it. */
  void setEnglishSpeed(int delta);
  void applyEnglishSpeed(void);   /* push the current delta at espeak */
  int getEnglishSpeed(void) { return this->englishSpeedDelta; }

  /* Set pitch delta
   * Parameter:
   *    pitch_delta (-100 .. 100, in percent)
   *    If input out of range, pitch_delta will restore to 0
   */
  void setPitch(int pitch_delta) { this->pitchDelta = this->audio->setPitch(pitch_delta); }
  int getPitch(void) { return this->pitchDelta; };

  /* Set volume delta
   * Parameter:
   *    volume_delta (-100 .. 100, in percent)
   *    If input out of range, volume_delta will restore to 0
   */
  void setVolume(int volume_delta){ this->volumeDelta = this->audio->setVolume(volume_delta); }
  int getVolume(void) { return this->volumeDelta; }

  /* Set rate delta
   * Parameter:
   *    rate_delta (-50 .. 100, in percent)
   *    If input out of range, rate_delta will restore to 0
   * Return: 0
   */
  void setRate(int rate_delta) { this->rateDelta = this->audio->setRate(rate_delta); }
  int getRate(void) { return this->rateDelta; }

  /**
   * Set English Voice
   * Parameter:
   *    voice - voice_kal_diphone (default male voice) or
   *            voice_cmu_us_slt_arctic_hts (female voice) or
   *            other Festival voice name if installed
   */
  void setEnglishVoice(const char* voice) { mEnglishVoice = voice; }
  const char* getEnglishVoice(void);

  void setPcmCache(bool b) { mPcmCache = b; }

  /**
   * Check whether is speaking
   */
  inline bool isSpeaking(void) { return !mSpeechQueue.empty(); }

  static void* speechDaemon(void* args);
  static int writePcm(short* pcm, int frames, void* arg, OverlapType type);
  void finishWritePcm(void);

  // Public entry point for Ekho::drainAudio(): hands the tail still sitting in
  // the overlap buffer and the resampler to the caller's callback.
  int drainAudio(SynthCallback* callback, void* userdata);
  int writeToSonicStream(short* pcm, int frames, OverlapType type);


  /*
     static int changeSamplerate(const short* source_data,
     long source_len, // len in 8 bits
     int source_rate,
     short* target_data,
     int target_rate);
     */

  /* get PCM, internal use only */
  const char* getPcmFromFestival(string text, int& size);
  const char* getPcmFromFlite(string text, int& size);
  void synthWithEspeak(string text);
  const char* getEnglishPcm(string text, int& size);

  short* getPcmFromServer(int port, const string& text, int& size, float amplifyRate);
  short* getPcmFromPiperServer(const string& text, int& size, int port);

  void setPunctuationMode(EkhoPuncType mode) { mPuncMode = mode; }

  bool isStopped;
  pthread_mutex_t mSpeechQueueMutex;

 private:
  int init(void);
  int initPcm(void);
  int initStream(void);
  void resetSynthesisState(void);
  void initEnglish(void);
  void closeStream(void);
  int outputSpeech(string text);

  bool mPcmCache;
  int tempoDelta;             // -50 .. 100 (%)
  int englishSpeedDelta;      // percent on the English base rate; see english.cpp
  int pitchDelta;             // -100 .. 100 (%)
  int volumeDelta;            // -100 .. 100 (%)
  int rateDelta;              // -50 .. 100 (%)
  const char* mEnglishVoice;  // eSpeak voice name for ASCII text; the default
                              // is set in libekho_impl.cpp ('en-us+f3')
  // Last voice name successfully handed to espeak_SetVoiceByName(). Per
  // instance, not file-static: a static was shared by every Ekho object, so a
  // second engine with a different --english-voice compared against the first
  // engine's value and kept the wrong voice.
  std::string mAppliedEnglishVoice;

  bool isRecording;
  bool isPaused;
  bool isEnded;
  bool isSoundInited;
  string player;  // "ogg123", "mplayer" or "play"
  SNDFILE* mSndFile;
  queue<SpeechOrder> mSpeechQueue;
  pthread_cond_t mSpeechQueueCond;

  // Sized from the voice pack's real sample rate in initStream(). The old
  // fixed PENDING_PCM_FRAMES (37192) was computed for the bundled 16 kHz GSM
  // voices; at 44100 Hz a single Mandarin syllable is ~33000 frames, so
  // `frames > remainBufferFrames` held on every syllable, the buffer was
  // flushed wholesale and mPendingFrames reset to 0 - which silently disabled
  // the syllable-overlap logic and produced staccato "one character at a time"
  // speech.
  short* mPendingPcm = nullptr;
  int mPendingPcmFrames = 0;
  int mPendingFrames;

  // The pending buffer is allocated one frame longer than mPendingPcmFrames.
  // writeToSonicStream()'s overlap search is anchored at mPendingPcm[
  // mPendingFrames] -- one past the last valid frame -- and tests that sample
  // first to decide whether to walk backwards into the previous audio at all.
  // The extra frame exists only so that read stays inside the allocation; what
  // is *in* it decides real output, see resetSynthesisState().

  bool isSpeechThreadInited;
  pthread_t speechThread;
  pthread_attr_t speechThreadAttr;

  const char* mAlphabetPcmCache[26];
  int mAlphabetPcmSize[26];

  EkhoPuncType mPuncMode;

  void filterSpaces(string &text);
  void translatePunctuations(string &text, EkhoPuncType mode);
};
}
#endif
