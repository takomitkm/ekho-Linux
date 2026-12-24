/* B14 behaviour regression: Character::split() must preserve the valid prefix
 * and stop on invalid UTF-8 (including invalid_code_point from utf8cpp), never
 * terminate and never continue past an undecodable sequence.
 *
 * Failure mode: upstream caught only invalid_utf8/not_enough_room, so a
 * surrogate (ED A0 80) threw invalid_code_point and reached std::terminate.
 */
#include "check.h"

#include <list>
#include <string>

#include "character.h"

using ekho::Character;
using namespace ektest;

namespace {
std::string joinCodes(const std::list<Character>& chars) {
    std::list<Character> copy = chars;
    return Character::join(copy);
}
}  // namespace

int main() {
    EK_SECTION("Character::split: empty string -> empty list");
    EK_STREQ(joinCodes(Character::split("")), "");

    EK_SECTION("Character::split: valid UTF-8 round-trips");
    EK_STREQ(joinCodes(Character::split("\xE4\xBD\xA0\xE5\xA5\xBD")),
             "\xE4\xBD\xA0\xE5\xA5\xBD");

    EK_SECTION("B14: lone surrogate (ED A0 80) -> empty list, no terminate");
    EK_STREQ(joinCodes(Character::split("\xED\xA0\x80")), "");

    EK_SECTION("B14: valid prefix + surrogate + suffix -> valid prefix only");
    EK_STREQ(joinCodes(Character::split("valid-prefix\xED\xA0\x80invalid-suffix")),
             "valid-prefix");

    EK_SECTION("B14: overlong sequence (C0 80) still truncates (invalid_utf8)");
    EK_STREQ(joinCodes(Character::split("abc\xC0\x80" "def")), "abc");

    EK_SECTION("B14: charLimit still caps output");
    EK_STREQ(joinCodes(Character::split("\xE4\xBD\xA0\xE5\xA5\xBD", 1)),
             "\xE4\xBD\xA0");

    return ektest::state().failures == 0 ? 0 : 1;
}
