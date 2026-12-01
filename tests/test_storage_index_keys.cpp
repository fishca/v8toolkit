// Regression vectors for the index string sort key (ADR-0026).
//
// Every key below was produced by the platform itself: the string was written
// into an indexed field of a copy of a real 1CD base in a way that leaves the
// index stale, then `1C:Designer /IBCheckAndRepair -ReIndex` rebuilt the index,
// and the key was read back.  Do not edit the vectors by hand: re-run the
// oracle instead, otherwise the test stops proving anything about the platform.

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/storage/index.h"

namespace {

std::string hexOf(const std::vector<std::uint8_t>& bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes) {
        text.push_back(digits[byte >> 4]);
        text.push_back(digits[byte & 0x0F]);
    }
    return text;
}

std::string sortKeyHex(std::u16string_view text) {
    std::vector<std::uint8_t> key;
    std::u16string error;
    if (!v8::storage::encodeStringSortKey(text, key, &error)) {
        return "error: " + v8::base::toUtf8(error);
    }
    return hexOf(key);
}

std::string repeated(const char* pair, std::size_t count) {
    std::string text;
    text.reserve(count * 2);
    for (std::size_t i = 0; i < count; ++i) {
        text += pair;
    }
    return text;
}

struct CharacterVector {
    char16_t point;
    const char* key;
};

/// One row per measured character.  Every key was produced by the platform:
/// the character was put into an indexed string field of a copy of a real base
/// and 1C rebuilt the index (`/IBCheckAndRepair -ReIndex`).  The context string
/// is "a" + character + "a", so the key also checks the alphabet switches.
constexpr CharacterVector kCharacterVectors[] = {
    {0x0020, "270427010700"},
    {0x0021, "27087927010700"},
    {0x0022, "270a9b27010700"},
    {0x0023, "270b6f27010700"},
    {0x0024, "270f0e27010700"},
    {0x0025, "270b7127010700"},
    {0x0026, "270b6b27010700"},
    {0x0027, "270a8d27010700"},
    {0x0028, "270aaf27010700"},
    {0x0029, "270ab127010700"},
    {0x002A, "270b5d27010700"},
    {0x002B, "270d6927010700"},
    {0x002C, "270727010700"},
    {0x002D, "27061027010700"},
    {0x002E, "270927010700"},
    {0x002F, "270b6727010700"},
    {0x0030, "271227010700"},
    {0x0031, "271427010700"},
    {0x0032, "271627010700"},
    {0x0033, "271827010700"},
    {0x0034, "271a27010700"},
    {0x0035, "271c27010700"},
    {0x0036, "271e27010700"},
    {0x0037, "272027010700"},
    {0x0038, "272227010700"},
    {0x0039, "272427010700"},
    {0x003A, "27085b27010700"},
    {0x003B, "27085427010700"},
    {0x003C, "270d7127010700"},
    {0x003D, "270d7327010700"},
    {0x003E, "270d7527010700"},
    {0x003F, "27088027010700"},
    {0x0040, "270b5b27010700"},
    {0x0041, "272727010700"},
    {0x0042, "272927010700"},
    {0x0043, "272b27010700"},
    {0x0044, "272d27010700"},
    {0x0045, "272f27010700"},
    {0x0046, "273127010700"},
    {0x0047, "273327010700"},
    {0x0048, "273527010700"},
    {0x0049, "273727010700"},
    {0x004A, "273927010700"},
    {0x004B, "273b27010700"},
    {0x004C, "273d27010700"},
    {0x004D, "273f27010700"},
    {0x004E, "274127010700"},
    {0x004F, "274327010700"},
    {0x0050, "274527010700"},
    {0x0051, "274727010700"},
    {0x0052, "274927010700"},
    {0x0053, "274b27010700"},
    {0x0054, "274d27010700"},
    {0x0055, "274f27010700"},
    {0x0056, "275127010700"},
    {0x0057, "275327010700"},
    {0x0058, "275527010700"},
    {0x0059, "275727010700"},
    {0x005A, "275927010700"},
    {0x005B, "270ab327010700"},
    {0x005C, "270b6927010700"},
    {0x005D, "270ab527010700"},
    {0x005E, "270d0f27010700"},
    {0x005F, "27060c27010700"},
    {0x0060, "270d0a27010700"},
    {0x0061, "272727010700"},
    {0x0062, "272927010700"},
    {0x0063, "272b27010700"},
    {0x0064, "272d27010700"},
    {0x0065, "272f27010700"},
    {0x0066, "273127010700"},
    {0x0067, "273327010700"},
    {0x0068, "273527010700"},
    {0x0069, "273727010700"},
    {0x006A, "273927010700"},
    {0x006B, "273b27010700"},
    {0x006C, "273d27010700"},
    {0x006D, "273f27010700"},
    {0x006E, "274127010700"},
    {0x006F, "274327010700"},
    {0x0070, "274527010700"},
    {0x0071, "274727010700"},
    {0x0072, "274927010700"},
    {0x0073, "274b27010700"},
    {0x0074, "274d27010700"},
    {0x0075, "274f27010700"},
    {0x0076, "275127010700"},
    {0x0077, "275327010700"},
    {0x0078, "275527010700"},
    {0x0079, "275727010700"},
    {0x007A, "275927010700"},
    {0x007B, "270ab727010700"},
    {0x007C, "270d7927010700"},
    {0x007D, "270ab927010700"},
    {0x007E, "270d7d27010700"},
    {0x0410, "275c0a0327010700"},
    {0x0411, "275c160327010700"},
    {0x0412, "275c180327010700"},
    {0x0413, "275c1a0327010700"},
    {0x0414, "275c240327010700"},
    {0x0415, "275c340327010700"},
    {0x0416, "275c3a0327010700"},
    {0x0417, "275c420327010700"},
    {0x0418, "275c5a0327010700"},
    {0x0419, "275c660327010700"},
    {0x041A, "275c6c0327010700"},
    {0x041B, "275c7c0327010700"},
    {0x041C, "275c8e0327010700"},
    {0x041D, "275c940327010700"},
    {0x041E, "275ca40327010700"},
    {0x041F, "275cac0327010700"},
    {0x0420, "275cb40327010700"},
    {0x0421, "275cba0327010700"},
    {0x0422, "275cc00327010700"},
    {0x0423, "275cce0327010700"},
    {0x0424, "275cde0327010700"},
    {0x0425, "275ce00327010700"},
    {0x0426, "275cf80327010700"},
    {0x0427, "275d0b0327010700"},
    {0x0428, "275d1f0327010700"},
    {0x0429, "275d230327010700"},
    {0x042A, "275d2b0327010700"},
    {0x042B, "275d2f0327010700"},
    {0x042C, "275d330327010700"},
    {0x042D, "275d3b0327010700"},
    {0x042E, "275d3f0327010700"},
    {0x042F, "275d450327010700"},
    {0x0430, "275c0a0327010700"},
    {0x0431, "275c160327010700"},
    {0x0432, "275c180327010700"},
    {0x0433, "275c1a0327010700"},
    {0x0434, "275c240327010700"},
    {0x0435, "275c340327010700"},
    {0x0436, "275c3a0327010700"},
    {0x0437, "275c420327010700"},
    {0x0438, "275c5a0327010700"},
    {0x0439, "275c660327010700"},
    {0x043A, "275c6c0327010700"},
    {0x043B, "275c7c0327010700"},
    {0x043C, "275c8e0327010700"},
    {0x043D, "275c940327010700"},
    {0x043E, "275ca40327010700"},
    {0x043F, "275cac0327010700"},
    {0x0440, "275cb40327010700"},
    {0x0441, "275cba0327010700"},
    {0x0442, "275cc00327010700"},
    {0x0443, "275cce0327010700"},
    {0x0444, "275cde0327010700"},
    {0x0445, "275ce00327010700"},
    {0x0446, "275cf80327010700"},
    {0x0447, "275d0b0327010700"},
    {0x0448, "275d1f0327010700"},
    {0x0449, "275d230327010700"},
    {0x044A, "275d2b0327010700"},
    {0x044B, "275d2f0327010700"},
    {0x044C, "275d330327010700"},
    {0x044D, "275d3b0327010700"},
    {0x044E, "275d3f0327010700"},
    {0x044F, "275d450327010700"},
    {0x0401, "275c34032701859d0500"},
    {0x0451, "275c34032701859d0500"},
    {0x0406, "275c600327010700"},
    {0x0456, "275c600327010700"},
    {0x0407, "275c60032701859d0500"},
    {0x0457, "275c60032701859d0500"},
    {0x0404, "275c380327010700"},
    {0x0454, "275c380327010700"},
    {0x0490, "275c1a03270185e0ad0500"},
    {0x0491, "275c1a03270185e0ad0500"},
    {0x040E, "275cce03270185910500"},
    {0x045E, "275cce03270185910500"},
    {0x04D8, "275c100327010700"},
    {0x04D9, "275c100327010700"},
    {0x0492, "275c1c0327010700"},
    {0x0493, "275c1c0327010700"},
    {0x049A, "275c6e0327010700"},
    {0x049B, "275c6e0327010700"},
    {0x04A2, "275c980327010700"},
    {0x04A3, "275c980327010700"},
    {0x04E8, "275ca80327010700"},
    {0x04E9, "275ca80327010700"},
    {0x04B0, "275cd80327010700"},
    {0x04B1, "275cd80327010700"},
    {0x04AE, "275cd60327010700"},
    {0x04AF, "275cd60327010700"},
    {0x04BA, "275ce80327010700"},
    {0x04BB, "275ce80327010700"},
    {0x00AB, "270aab27010700"},
    {0x00BB, "270aad27010700"},
    {0x201E, "270aa127010700"},
    {0x201C, "270a9d27010700"},
    {0x201D, "270a9f27010700"},
    {0x2018, "270a8f27010700"},
    {0x2019, "270a9127010700"},
    {0x2116, "27414327010800"},
    {0x2014, "27061b27010700"},
    {0x2013, "27061927010700"},
    {0x2026, "2709090927010900"},
    {0x2022, "270b8127010700"},
    {0x00B7, "270a4e27010700"},
    {0x00B0, "270d5a27010700"},
    {0x00B1, "270d6b27010700"},
    {0x00D7, "270d6f27010700"},
    {0x00F7, "270d6d27010700"},
    {0x20AC, "270f3c27010700"},
    {0x00A7, "270d1a27010700"},
    {0x00A9, "270d1e27010700"},
    {0x00AE, "270d2027010700"},
    {0x2122, "274d3f27010800"},
    {0x2044, "270d220427010700"},
    {0x00A6, "270d7b27010700"},
    {0x00A4, "270f0a27010700"},
    {0x00A0, "270427010700"},
    {0x00AD, "2727010600"},
};

struct StringVector {
    const char16_t* text;
    const char* key;
};

constexpr StringVector kStringVectors[] = {
    {u"0\u04510", "125c34031201859d0500"},
    {u"0\u0451", "125c3401859d00"},
    {u"\u0451", "5c3401869d00"},
    {u"0\u0451\u04510", "125c3434031201859d869d0500"},
    {u"\u04510\u0451", "5c3403125c3401869d859d00"},
    {u"0\u04510\u04510", "125c3403125c34031201859d859d0500"},
    {u"0\u0451-0-\u0451", "125c340306101206105c3401859d839d00"},
    {u"00", "1212010600"},
    {u"0\u045100", "125c3403121201859d0600"},
    {u"\u0451\u2116", "5c3403414301869d0600"},
    {u"\u2116\u0451", "41435c3401849d00"},
    {u"a\u2026", "27090909010800"},
    {u"a\u2116a", "27414327010800"},
    {u"a\u00A0", "2704010600"},
    {u"\u00A0", "04010500"},
    {u"a\u00AD", "27010500"},
    {u"\u00AD", "0100"},
    {u"a", "27010500"},
    {u"a   ", "27010500"},
    {u"", "0100"},
};

} // namespace

V8_TEST(onecd_index_character_weights) {
    int mismatches = 0;
    for (const CharacterVector& vector : kCharacterVectors) {
        std::u16string text = u"a";
        text.push_back(vector.point);
        text.push_back(u'a');
        const std::string actual = sortKeyHex(text);
        if (actual != vector.key) {
            ++mismatches;
            if (mismatches <= 10) {
                std::cerr << "  U+" << std::hex << static_cast<unsigned>(vector.point) << std::dec << " expected "
                          << vector.key << " got " << actual << '\n';
            }
        }
    }
    CHECK_EQ(mismatches, 0);
}

V8_TEST(onecd_index_string_keys_secondary_level) {
    for (const StringVector& vector : kStringVectors) {
        CHECK_EQ(sortKeyHex(vector.text), std::string(vector.key));
    }
    // The element count of the tail moves into extra 0x45 bytes every 64
    // elements; a string of 128 zeros after an accented letter is measured.
    std::u16string longTail = u"\u0451";
    longTail.append(128, u'0');
    CHECK_EQ(sortKeyHex(longTail),
             "5c3403" + repeated("12", 128) + "01869d454400");
    // The accent distance is one 0x46 byte per 64 elements plus 0x86 - rest.
    std::u16string farAccent(127, u'0');
    farAccent.push_back(u'\u0451');
    CHECK_EQ(sortKeyHex(farAccent),
             repeated("12", 127) + "5c34" + "0146479d00");
}

V8_TEST(onecd_index_unknown_character_is_refused) {
    std::vector<std::uint8_t> key;
    std::u16string error;
    // A CJK ideograph: measured candidates so far cover Latin, Cyrillic and
    // typography only, and a guessed weight would corrupt the tree.
    CHECK(!v8::storage::encodeStringSortKey(u"\u4E2D", key, &error));
    CHECK(error.find(u"U+4E2D") != std::u16string::npos);
}

