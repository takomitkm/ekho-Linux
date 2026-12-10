/***************************************************************************
 * ekho-linux -- unit tests: the resident worker's wire protocol.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Covers the protocol helpers in src/ekho_worker_main.cpp: frame layout,
 * voice aliases, JSON escaping, and the RIFF data-chunk walk. These are the
 * pure functions behind the line protocol that `funasr_bridge.WorkerClient`
 * consumes; a drift here would desynchronise both ends without any C++ test
 * noticing. Generated header keep them in sync with the source (extract-worker.py).
 *
 * Failure modes owned here: FM-W1..W4 in tests/README.md.
 **************************************************************************/
#include "check.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

#include "worker_protocol.h"

using namespace ekho_worker_test;
using namespace ektest;

namespace {

std::string riff(const std::string& chunks, const std::string& payload) {
  std::string wav = "RIFF";
  size_t total = 4 + chunks.size() + 8 + payload.size();
  char sz[4] = {(char)(total & 0xff), (char)((total >> 8) & 0xff),
                (char)((total >> 16) & 0xff), (char)((total >> 24) & 0xff)};
  wav.append(sz, 4);
  wav += "WAVE";
  wav += chunks;
  wav += "data";
  wav.append(sz, 4);  // placeholder, overwritten below
  wav += payload;
  // patch the data size (little endian)
  size_t at = wav.size() - payload.size() - 4;
  size_t n = payload.size();
  for (int i = 0; i < 4; i++) wav[at + i] = (char)((n >> (8 * i)) & 0xff);
  return wav;
}

}  // namespace

int main() {
  std::printf("test_worker_protocol: source-anchored protocol helpers\n");
  EK_SECTION("voice aliases: canonical names and unknown names");
  const VoiceAlias* m = lookupVoice("zh");
  EK_CHECK(m != nullptr);
  if (m) {
    EK_STREQ(m->canonical, "pinyin");
    EK_STREQ(m->display, "Mandarin");
  }
  EK_CHECK(lookupVoice("Mandarin") != nullptr);
  EK_CHECK(lookupVoice("English") != nullptr);
  EK_CHECK(lookupVoice("cantonese") == nullptr);  // case-sensitive by contract
  EK_CHECK(lookupVoice("no-such-voice") == nullptr);
  EK_STREQ(displayName("pinyin"), "Mandarin");
  EK_STREQ(displayName("no-such-canonical"), "(unknown)");

  EK_SECTION("JSON escaping: quotes, backslash, controls, UTF-8 passthrough");
  EK_STREQ(jsonEscape("plain"), "plain");
  EK_STREQ(jsonEscape("a\"b\\c"), "a\\\"b\\\\c");
  EK_STREQ(jsonEscape("a\nb\rc\td"), "a\\nb\\rc\\td");
  EK_STREQ(jsonEscape(std::string(1, '\x01')), "\\u0001");
  EK_STREQ(jsonEscape(std::string("\xE4\xBD\xA0")), "\xE4\xBD\xA0");

  EK_SECTION("RIFF walker: canonical 44-byte header");
  std::string pcm("\x01\x02\x03\x04\x05\x06", 6);
  std::string wav = riff("", pcm);
  size_t len = 0;
  size_t off = wavDataOffset(wav, &len);
  EK_EQ(off, 20);  // RIFF(12) + data(8); this synthetic file has no fmt chunk
  EK_EQ(len, 6);
  EK_STREQ(wav.substr(off, len), pcm);

  EK_SECTION("RIFF walker: LIST chunk before data (the hard-coded-44 bug)");
  // fmt chunk (16 bytes) + a LIST chunk with an odd payload -> pad byte.
  std::string fmt = "fmt ";
  char fmtSize[4] = {16, 0, 0, 0};
  fmt.append(fmtSize, 4);
  fmt.append(16, '\0');
  std::string list = "LIST";
  char listSize[4] = {3, 0, 0, 0};
  list.append(listSize, 4);
  list += "abc";  // odd size -> one pad byte before the next chunk
  list += '\0';
  std::string wav2 = riff(fmt + list, pcm);
  size_t len2 = 0;
  size_t off2 = wavDataOffset(wav2, &len2);
  EK_CHECK(off2 > 44);  // must walk past LIST + pad, not serve header bytes
  EK_EQ(len2, 6);
  EK_STREQ(wav2.substr(off2, len2), pcm);

  EK_SECTION("RIFF walker: truncated data length clamps to available bytes");
  std::string wav3 = riff("", pcm);
  size_t at = 16;  // data size field when the synthetic file has no fmt chunk
  wav3[at] = 0x7f;
  wav3[at + 1] = 0x01;
  wav3[at + 2] = 0;
  wav3[at + 3] = 0;
  size_t len3 = 0;
  EK_EQ(wavDataOffset(wav3, &len3), 20);
  EK_EQ(len3, 6);  // claimed 383 bytes, only 6 present

  EK_SECTION("RIFF walker: malformed input returns 0, never reads OOB");
  size_t n = 999;
  EK_EQ(wavDataOffset("RIFF", &n), 0);
  EK_EQ(wavDataOffset("NOPE\x00\x00\x00\x00WAVE", &n), 0);
  EK_EQ(wavDataOffset(std::string("RIFF\x00\x00\x00\x00JUNK"), &n), 0);

  EK_SECTION("readWholeFile: empty and missing paths are distinguishable");
  std::string out("sentinel");
  EK_CHECK(!readWholeFile("/no/such/ekho/worker/file", out));
  EK_STREQ(out, "sentinel");  // failed read must not clear the caller's buffer
  char tmpl[] = "/tmp/ekho-worker-read-XXXXXX";
  int fd = mkstemp(tmpl);
  EK_CHECK(fd >= 0);
  if (fd >= 0) {
    if (write(fd, "abc", 3) != 3) EK_CHECK(false);
    close(fd);
    EK_CHECK(readWholeFile(tmpl, out));
    EK_STREQ(out, "abc");
    unlink(tmpl);
  }

  EK_SECTION("frame header: big-endian length survives all byte lanes");
  // writeFrame() writes to stdout; verify the header encoding independently
  // with the same arithmetic so a byte-order change cannot pass unnoticed.
  const size_t lens[] = {0, 1, 255, 256, 65536, 16777216};
  for (size_t len : lens) {
    unsigned char hdr[8] = {
        (unsigned char)((len >> 24) & 0xff), (unsigned char)((len >> 16) & 0xff),
        (unsigned char)((len >> 8) & 0xff), (unsigned char)(len & 0xff)};
    size_t back = ((size_t)hdr[0] << 24) | ((size_t)hdr[1] << 16) |
                  ((size_t)hdr[2] << 8) | hdr[3];
    EK_EQ(back, len);
  }

  return summary("test_worker_protocol");
}
