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
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
// config.h defines ENABLE_CURL, so it must be included before the guard that
// depends on it: the old order (curl.h under #ifdef ENABLE_CURL, then
// config.h) meant the header was never pulled in and any --with-curl build
// failed on undeclared curl_* symbols.
#include "config.h"
#ifdef ENABLE_CURL
#include <curl/curl.h>
#endif
#include "ekho.h"
#include "ekho_dict.h"
#include "ekho_impl.h"
#include "ssml.h"
#include "audio.h"
#include "utf8.h"

#ifdef ENABLE_ESPEAK
#include "espeak-ng/speak_lib.h"
#endif

using namespace ekho;
using namespace std;

// Decode the single UTF-8 code point that makes up `text` for the
// isolated-punctuation check. Returns true only when the whole string is one
// valid code point; on a utf8cpp error it logs and returns false with code
// reset to 0, so synth2() never replaces punctuation on a failed decode.
bool EkhoImpl::decodeSingleUtf8CodePoint(const string& text, int& code) {
  code = 0;
  const char *c = text.c_str();
  try {
    code = utf8::next(c, c + text.length());
  } catch (utf8::not_enough_room &) {
    cerr << "synth2: incomplete UTF8 sequence" << endl;
    return false;
  } catch (utf8::invalid_utf8 &) {
    cerr << "synth2: invalid UTF8 encoding" << endl;
    return false;
  } catch (utf8::invalid_code_point &) {
    cerr << "synth2: invalid UTF8 code point" << endl;
    return false;
  }
  // The string is a single code point only if the decoder consumed the WHOLE
  // range, not merely hit a NUL byte. Testing *c != '\0' is wrong for strings
  // with an embedded NUL (e.g. "a\0b"): utf8::next stops after the first code
  // point at the '\0' and *c == '\0' would falsely report a single code point
  // while bytes remain. Compare the cursor against the end of the string
  // instead (c advanced exactly past the decoded code point iff it is last).
  if (c != text.data() + text.size()) {
    // Decoded a valid prefix, but the string is more than one code point.
    code = 0;
    return false;
  }
  return true;
}

// 这里返回给callback的pcm未经speed和pitch的调整
int EkhoImpl::synth2(string text, SynthCallback* callback, void* userdata) {
  if (text.empty()) {
    return 0;
  }

  Ekho::synthCallback = callback;
  if (EkhoImpl::mDebug) {
    cerr << "speaking lang(" << mDict.getLanguage() << "): '" << text << "'" << endl;
  }

  // Start from the state a freshly started process is in: the same text has to
  // render the same bytes whatever this process spoke before. See the comment
  // on EkhoImpl::resetSynthesisState().
  this->resetSynthesisState();

  // Initialise espeak if this is the first synthesis. Upstream only ever did
  // this from speechDaemon(), the background thread behind speak() and
  // blockSpeak(), so a caller using Ekho::synth4() left espeak uninitialised:
  // espeak_SetVoiceByName() then returned EE_NOT_FOUND (2) and English was
  // synthesised with whatever default espeak happened to have. Idempotent.
  initEnglish();

  if (!userdata) {
    userdata = this;
  }

  // Record the caller's context for the espeak leg. espeak's synth callback has
  // no userdata parameter of its own, so without this the PCM espeak produces
  // is handed back to Ekho::synthCallback() tagged with the EkhoImpl rather
  // than with whatever the caller passed to synth4().
  Ekho::synthUserdata = userdata;

  //this->isStopped = false;
  this->isPaused = false;
  float pause = 0;
  int size = 0;
  const char* pPcm = nullptr;
  short* shortPcm = nullptr;

  if (mDict.getLanguage() == ENGLISH) {
    // English has no voice pack: the whole utterance comes from espeak. This
    // used to return 0 without synthesising anything, so `ekho -v English -o
    // out.wav` wrote a 44-byte (header-only) WAV and ekho-stream/ekho-server
    // produced no PCM at all. The mixed Chinese/English path never noticed,
    // because there espeak is entered per word from synthesize() instead.
    // synthWithEspeak() uses Ekho::synthCallback/synthUserdata, both of which
    // were set above.
    synthWithEspeak(text);
    return 0;
  }

  // check whehter voice file available
  if (!mDict.mVoiceFileType && mDict.getLanguage() != ENGLISH) {
    cerr << "Voice file not found." << endl;
    return -1;
  }

  // process SSML
  if (mDebug) {
    cerr << "supportSsml:" << this->supportSsml << endl;
  }

  if (this->supportSsml) {
    if (Ssml::isAudio(text)) {
      if (mDebug) {
        cerr << "isAudio, play" << endl;
      }
      this->audio->play(Ssml::getAudioPath(text));
      return 0;
    }
    
    text = Ssml::stripTags(text);
    if (text.empty()) {
      return 0;
    }
  }

  // check punctuation
  if (mSpeakIsolatedPunctuation && !text.empty() && text.length() <= 3) {
    int code = 0;
    if (decodeSingleUtf8CodePoint(text, code) &&
        mDict.isPunctuationChar(code, EKHO_PUNC_ALL))
      text = mDict.getPunctuationName(code);
  }

  // translate punctuations
  translatePunctuations(text, mPuncMode);

  // filter spaces
  Ssml::filterSpaces(text);
  if (EkhoImpl::mDebug) {
    cerr << "filterSpaces: " << text << endl;
  }


  list<Word> wordlist = Word::split(text);
  list<PhoneticSymbol *>::iterator phon_symbol;
  for (list<Word>::iterator word = wordlist.begin(); word != wordlist.end();
       word++) {
    if (this->isStopped) {
      break;
    }

    if (EkhoImpl::mDebug) {
      cerr << "word(" << word->type << "): " << word->text << endl;
    }

    switch (word->type) {
      case FULL_PAUSE:
        pause += 1;
        break;
      case HALF_PAUSE:
        pause += 0.5;
        break;
      case QUATER_PAUSE:
        pause += 0.25;
        break;
      case PHONETIC:
        phon_symbol = word->symbols.begin();
        pPcm = (*phon_symbol)->getPcm(mDict.mVoiceFile, size);
        if (pPcm && size > 0)
          callback((short *)pPcm, size / 2, userdata, OVERLAP_QUIET_PART);
        break;

      case ENGLISH_TEXT:
        if (pause > 0) {
          word--;  // turn back pointer
          if (pause > 1)
            pPcm = this->mDict.getFullPause()->getPcm(size);
          else if (pause >= 0.5)
            pPcm = this->mDict.getHalfPause()->getPcm(size);
          else
            pPcm = this->mDict.getQuaterPause()->getPcm(size);
          pause = 0;
          callback((short *)pPcm, size / 2, userdata, OVERLAP_NONE);
        } else {
          char c;
          if ((word->text.length() == 1) &&
              (c = tolower(word->text.c_str()[0])) && c >= 'a' && c <= 'z') {
      		  /*
                  if (!mAlphabetPcmCache[c - 'a'])
                    mAlphabetPcmCache[c - 'a'] =
                        getEnglishPcm(word->text, mAlphabetPcmSize[c - 'a']);

                  pPcm = mAlphabetPcmCache[c - 'a'];
                  size = mAlphabetPcmSize[c - 'a'];
      	    */

            // use pinyin-huang alphabet
      	    phon_symbol = word->symbols.begin();
      	    pPcm = (*phon_symbol)->getPcm(mDict.mVoiceFile, size);
            callback((short *)pPcm, size / 2, userdata, OVERLAP_NONE);
          } else {
            finishWritePcm(); // flush Chinese pcm in case of different sample rate
            pPcm = this->getEnglishPcm(word->text, size);
            if (pPcm && size > 0) {
              callback((short *)pPcm, size / 2, userdata, OVERLAP_NONE);
              delete[] pPcm;
              pPcm = nullptr;
              this->audio->setSampleRate(this->audio->sampleRate);
              finishWritePcm(); // flush English pcm in case of different sample rate
            }
          }
        }
        break;

      case NON_ENGLISH:
        if (pause > 0) {
          word--;  // turn back pointer
          if (pause >= 1)
            pPcm = this->mDict.getFullPause()->getPcm(size);
          else if (pause >= 0.5)
            pPcm = this->mDict.getHalfPause()->getPcm(size);
          else
            pPcm = this->mDict.getQuaterPause()->getPcm(size);
          pause = 0;
          callback((short *)pPcm, size / 2, userdata, OVERLAP_NONE);
        } else {
          if (word->bytes) {
            PhoneticSymbol word_symbol("", word->offset, word->bytes);
            pPcm = word_symbol.getPcm(mDict.mVoiceFile, size);
            callback((short *)pPcm, size / 2, userdata, OVERLAP_QUIET_PART);
          } else {
            // speak the word one by one
            list<OverlapType>::iterator type = word->overlapTypes.begin();
            for (list<PhoneticSymbol *>::iterator symbol =
                word->symbols.begin();
                symbol != word->symbols.end(); symbol++) {
              Language lang = mDict.getLanguage();
              if (lang == MANDARIN || lang == CANTONESE) {
                pPcm = (*symbol)->getPcm(mDict.mVoiceFile, size);
                if (pPcm && size > 0) {
                  //cerr << (*symbol)->symbol << ": " << size << endl;
                  callback((short *)pPcm, size / 2, userdata, *type);
                }
              } else {
                string path = mDict.mDataPath + "/" + mDict.getVoice();
                pPcm =
                    (*symbol)->getPcm(path.c_str(), mDict.mVoiceFileType, size);
                if (pPcm && size > 0)
                  callback((short *)pPcm, size / 2, userdata, *type);
              }

              // speak Mandarin for Chinese
              if (!pPcm && lang == TIBETAN) {
                string path = mDict.mDataPath + "/pinyin";
                pPcm =
                    (*symbol)->getPcm(path.c_str(), mDict.mVoiceFileType, size);
                if (pPcm && size > 0)
                  callback((short *)pPcm, size / 2, userdata, *type);
              }

              if (!mPcmCache) (*symbol)->setPcm(0, 0);

              type++;
            }
          }
        }
        break;

      case RECORDING:
        shortPcm = this->audio->readPcmFromAudioFile(mDict.mDataPath + "/" +
           mDict.getVoice() + "/" + word->text, size);
        if (shortPcm) {
          callback(shortPcm, size, userdata, OVERLAP_QUIET_PART);
          delete[] shortPcm;
          shortPcm = nullptr;
        }
        break;

      case EMOTIVOICE:
        // 通过EmotiVoice合成中文
        shortPcm = this->getPcmFromServer(Ekho::EMOTIVOICE_PORT, word->text, size, Ekho::EMOTIVOICE_AMPLIFY_RATE);
        if (shortPcm) {
          callback(shortPcm, size, userdata, OVERLAP_QUIET_PART);
          delete[] shortPcm;
          shortPcm = nullptr;
        }
        break;

      case ZHTTS:
        finishWritePcm(); // flush pcm in case of different sample rate
        shortPcm = this->getPcmFromServer(Ekho::ZHTTS_PORT, word->text, size, Ekho::ZHTTS_AMPLIFY_RATE);
        if (shortPcm) {
          callback(shortPcm, size, userdata, OVERLAP_QUIET_PART);
          delete[] shortPcm;
          shortPcm = nullptr;
          this->audio->setSampleRate(this->audio->sampleRate);
          finishWritePcm(); // flush pcm in case of different sample rate
        }
        break;

      case PIPER:
        finishWritePcm(); // flush pcm in case of different sample rate
        shortPcm = this->getPcmFromPiperServer(word->text, size, Ekho::PIPER_MANDARIN_PORT);
        if (shortPcm) {
          callback(shortPcm, size, userdata, OVERLAP_QUIET_PART);
          delete[] shortPcm;
          shortPcm = nullptr;
          this->audio->setSampleRate(this->audio->sampleRate);
          finishWritePcm(); // flush pcm in case of different sample rate
        }
        break;
    }
  }  // end of for

  // send a signal to abort for Android
  if (userdata) {
    callback(0, 0, userdata, OVERLAP_NONE);
  }
  /* there is flush logic outside synth2, no need here
  else {
    callback(0, 0, this, OVERLAP_NONE);
  }*/

  return 0;
}
 
#include <iostream>  
#include <cstring>  
#ifndef __MINGW32__
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif
// It's caller's responsibility to delete the returned pointer
#ifndef __MINGW32__
short* EkhoImpl::getPcmFromServer(int port, const string& text, int& size, float amplifyRate) {
  if (mDebug) {
    cerr << "getPcmFromServer(" << port << ", " << text << ")" << endl;
  }

  // 创建socket  
  int sock = socket(AF_INET, SOCK_STREAM, 0);  
  if (sock == -1) {  
    std::cerr << "Failed to create socket" << std::endl;  
    return nullptr;
  }  

  // 设置服务器地址结构体  
  struct sockaddr_in server_addr;  
  server_addr.sin_family = AF_INET;  
  server_addr.sin_port = htons(port); // 服务器端口号  
  server_addr.sin_addr.s_addr = inet_addr("127.0.0.1"); // 服务器IP地址  
  memset(&(server_addr.sin_zero), 0, 8);  

  // 连接服务器  
  if (connect(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) == -1) {  
    std::cerr << "Failed to connect to server at port " << port << std::endl;  
    close(sock);  
    return nullptr;
  }  

  // 发送数据  
  if (send(sock, text.c_str(), strlen(text.c_str()), 0) == -1) {  
      std::cerr << "Failed to send message" << std::endl;  
      close(sock);  
      return nullptr;
  }  

  // 接收数据
  char buffer[1024]; 
  memset(buffer, 0, sizeof(buffer)); 

  if (recv(sock, buffer, sizeof(buffer), 0) == -1) {
    std::cerr << "Failed to receive message" << std::endl;  
    close(sock);
    return nullptr;
  }
  //std::cout << "Received message: " << buffer << std::endl;  

  // 关闭socket连接  
  close(sock);

  if (strlen(buffer) > 0) {
    // 返回的是本地文件路径
    // @TODO: convert samplerate from 16000 to ...
    short* pcm = this->audio->readPcmFromAudioFile(buffer, size);

    if (mDebug) {
      cerr << "getPcmFromServer: path=" << buffer << ", size=" << size << endl;
    } else {
      remove(buffer);
    }

    // amplify
    if (amplifyRate != 1) {
      short* amplifiedPcm = this->audio->amplifyPcm(pcm, size, amplifyRate);
      delete[] pcm;
      pcm = nullptr;
      return amplifiedPcm;
    } else {
      return pcm;
    }
  }

  return nullptr;
}
#endif

// 回调：直接把 CURL 数据写入文件（不存字符串！不占内存！）
#ifdef ENABLE_CURL
/* Piper back end: HTTP client for a local piper server. Only compiled
   when libcurl was found at configure time (--with-curl, the default). */
size_t curlWriteToFile(void* contents, size_t size, size_t nmemb, std::ofstream* file) {
  size_t n = size * nmemb;
  file->write((char*)contents, n);
  return n;
}

// It's caller's responsibility to delete the returned pointer
short* EkhoImpl::getPcmFromPiperServer(const string& text, int& size, int port) {
  CURL* curl = curl_easy_init();
  if (!curl) {
      std::cerr << "Failed to initialize curl" << std::endl;
      return nullptr;
  }

  // 2. Set POST data (JSON format)
  string escapedText;
  escapedText.reserve(text.size() * 2); // Pre-allocate space for efficiency

  for (char c : text) {
      switch (c) {
          case '"':  escapedText += "\\\""; break;  // Escape double quote
          case '\\': escapedText += "\\\\"; break;  // Escape backslash
          case '\n': escapedText += "\\n";  break;  // Escape newline
          case '\r': escapedText += "\\r";  break;  // Escape carriage return
          case '\t': escapedText += "\\t";  break;  // Escape tab
          default:   escapedText += c;      break;  // Normal character, add as-is
      }
  }
  string postData = ("{\"text\":\"" + escapedText + "\"}");

  // 3. Configure curl options
  struct curl_slist* headers = nullptr;
  string portStr = std::to_string(port);
  headers = curl_slist_append(headers, "Content-Type: application/json");  // JSON header
  std::string url = "http://127.0.0.1:" + portStr;

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_POST, 1L);          // Enable POST
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postData.c_str());  // POST data
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, postData.length());

  // 4. Set response callback
  string tmpFilePath = Audio::genTempFilename();
  if (tmpFilePath.empty()) {
      // genTempFilename() returns "" when mkstemp() failed: there is no file
      // to write the response into or read back from.
      size = 0;
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);
      return nullptr;
  }
  std::ofstream wavfile(tmpFilePath, std::ios::binary); // 必须加 binary
  if (!wavfile.is_open()) {
      // mkstemp created the file, but we cannot open it for writing the curl
      // response into. Report failure (size=0) instead of decoding an empty
      // or unwritable file. Preserve the mDebug temp-file retention contract.
      std::cerr << "getPcmFromPiperServer: cannot open temp file " << tmpFilePath << std::endl;
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);
      if (!mDebug) {
          remove(tmpFilePath.c_str());
      }
      size = 0;
      return nullptr;
  }
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteToFile);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wavfile);

  // 5. Send request
  CURLcode res = curl_easy_perform(curl);

  // 6. Cleanup
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);

  wavfile.close();

  // Only decode when the HTTP request succeeded and the whole response was
  // written to the file. A failed request or a stream write error must not
  // fall through to readPcmFromAudioFile(), which would otherwise read an
  // empty/partial file and could hand back garbage as if it were valid PCM.
  if (res != CURLE_OK || !wavfile) {
      std::cerr << "getPcmFromPiperServer: request/write failed (res="
                << curl_easy_strerror(res) << ")" << std::endl;
      if (!mDebug) {
          remove(tmpFilePath.c_str());
      }
      size = 0;
      return nullptr;
  }

  short* pcm = this->audio->readPcmFromAudioFile(tmpFilePath, size);

  if (mDebug) {
    cerr << "getPcmFromPiperServer: path=" << tmpFilePath << ", readPcmFromAudioFile size=" << size << endl;
  } else {
    remove(tmpFilePath.c_str());
  }
  return pcm;

  // amplify
  /*
  short* amplifiedPcm = this->audio->amplifyPcm(pcm, size, 0.8);
  delete[] pcm;
  pcm = nullptr;
  return amplifiedPcm;*/

  return nullptr;
}

#else  /* !ENABLE_CURL */
size_t curlWriteToFile(void *, size_t size, size_t nmemb, std::ofstream *) {
  return size * nmemb;
}

short *EkhoImpl::getPcmFromPiperServer(const string &, int &size, int) {
  size = 0;
  std::cerr << "ekho: built without libcurl; the piper back end is "
               "unavailable (reconfigure with --with-curl)." << std::endl;
  return nullptr;
}
#endif  /* ENABLE_CURL */
// MINGW_STUB_getPcmFromServer
// The real implementation opens a socket to an EmotiVoice / zhtts HTTP server.
// (comment referenced winsock2.h, removed with the Windows branches)
// that collides with C++17 std::byte, so the whole path is excluded on MinGW.
// Returning nullptr makes those optional neural backends fail gracefully.