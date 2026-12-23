/* B14 behaviour regression (second audit): the isolated-punctuation decode
 * branch of EkhoImpl::synth2() is not reachable in a unit test without a
 * full voice pack, so its decode is extracted into
 * EkhoImpl::decodeSingleUtf8CodePoint() and tested directly here.
 *
 * Oracle: true only when the whole string is exactly one valid UTF-8 code
 * point (code set). Every failure mode returns false with code == 0 and logs,
 * so synth2() leaves the text untouched — it never replaces punctuation on a
 * failed or partial decode.
 *
 * Failure modes: empty string, incomplete sequence, invalid leading byte,
 * overlong sequence, surrogate, valid prefix + bad tail (decodes the prefix
 * but is not a single code point), bad byte followed by valid punctuation,
 * two punctuation chars; plus valid punctuation (fullwidth comma, ASCII '?')
 * and a normal CJK char round-trip.
 */
#include "check.h"

#include <string>

#include "ekho_impl.h"

using ekho::EkhoImpl;
using namespace ektest;

static bool decode(const std::string& s, int& code) {
    return EkhoImpl::decodeSingleUtf8CodePoint(s, code);
}

int main() {
    int code = -1;

    EK_SECTION("valid single punctuation: U+FF0C fullwidth comma (EF BC 8C)");
    EK_CHECK(decode("\xEF\xBC\x8C", code));
    EK_EQ(code, 0xFF0C);

    EK_SECTION("valid single ASCII punctuation '?'");
    EK_CHECK(decode("?", code));
    EK_EQ(code, '?');

    EK_SECTION("valid normal CJK char U+4F60 (E4 BD A0) decodes");
    EK_CHECK(decode("\xE4\xBD\xA0", code));
    EK_EQ(code, 0x4F60);

    EK_SECTION("empty string: false, code 0");
    code = -1;
    EK_CHECK(!decode("", code));
    EK_EQ(code, 0);

    EK_SECTION("incomplete sequence E4 BD: false (not_enough_room), code 0");
    code = -1;
    EK_CHECK(!decode("\xE4\xBD", code));
    EK_EQ(code, 0);

    EK_SECTION("invalid leading byte FF: false (invalid_utf8), code 0");
    code = -1;
    EK_CHECK(!decode("\xFF", code));
    EK_EQ(code, 0);

    EK_SECTION("overlong sequence C0 80: false, code 0");
    code = -1;
    EK_CHECK(!decode("\xC0\x80", code));
    EK_EQ(code, 0);

    EK_SECTION("surrogate ED A0 80: false (invalid_code_point), code 0");
    code = -1;
    EK_CHECK(!decode("\xED\xA0\x80", code));
    EK_EQ(code, 0);

    EK_SECTION("valid prefix 'a' + surrogate tail: false, code 0");
    code = -1;
    EK_CHECK(!decode("a\xED\xA0\x80", code));
    EK_EQ(code, 0);

    EK_SECTION("valid punctuation + trailing char: false, code 0");
    code = -1;
    EK_CHECK(!decode("\xEF\xBC\x8Cx", code));
    EK_EQ(code, 0);

    EK_SECTION("bad byte followed by valid punctuation: false, code 0");
    code = -1;
    EK_CHECK(!decode("\xFF\xEF\xBC\x8C", code));
    EK_EQ(code, 0);

    EK_SECTION("two fullwidth commas: false (multi-code-point string), code 0");
    code = -1;
    EK_CHECK(!decode("\xEF\xBC\x8C\xEF\xBC\x8C", code));
    EK_EQ(code, 0);

    /* ---- embedded NUL: the old `*c != '\0'` test was fooled by a NUL that is
     * NOT the string terminator. These strings are built with an explicit
     * length so the NUL byte is genuinely inside the std::string (a
     * const char* constructor would truncate at it). The helper must reject
     * them because the whole string is more than one code point. */

    EK_SECTION("embedded NUL: \"a\\0b\" (3 bytes) -> false, code 0");
    code = -1;
    EK_CHECK(!decode(std::string("a\0b", 3), code));
    EK_EQ(code, 0);

    EK_SECTION("leading embedded NUL: \"\\0a\" (2 bytes) -> false, code 0");
    code = -1;
    EK_CHECK(!decode(std::string("\0a", 2), code));
    EK_EQ(code, 0);

    // A single NUL byte IS exactly one code point (U+0000) and must still be
    // accepted, proving the fix keys on reaching end-of-range, not on the byte
    // value (a NUL is a legal code point).
    EK_SECTION("single NUL byte (1 byte) -> true, code 0");
    code = -1;
    EK_CHECK(decode(std::string("\0", 1), code));
    EK_EQ(code, 0);

    // Two code points with a NUL between them must be rejected as multi.
    EK_SECTION("\"\\0\\0\" (2 bytes, two NUL code points) -> false, code 0");
    code = -1;
    EK_CHECK(!decode(std::string("\0\0", 2), code));
    EK_EQ(code, 0);

    // Regression: single valid ASCII char followed by real terminator -> true.
    EK_SECTION("single 'a' (real end) -> true, code 'a'");
    code = -1;
    EK_CHECK(decode("a", code));
    EK_EQ(code, 'a');

    return summary("test_synth_punct");
}
