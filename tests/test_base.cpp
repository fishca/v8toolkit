#include <string>

#include "test_framework.h"
#include "v8/base/decimal.h"
#include "v8/base/guid.h"
#include "v8/base/string_utils.h"

using v8::base::Decimal;
using v8::base::Guid;

V8_TEST(guid_parse_and_format) {
    const auto guid = Guid::parse(u"6f4b8e2a-1c3d-4e5f-8a9b-0c1d2e3f4a5b");
    CHECK(guid.has_value());
    CHECK_EQ(guid->toString(), u"6f4b8e2a-1c3d-4e5f-8a9b-0c1d2e3f4a5b");
    CHECK(!guid->isNull());

    const auto braced = Guid::parse(u"{6F4B8E2A-1C3D-4E5F-8A9B-0C1D2E3F4A5B}");
    CHECK(braced.has_value());
    CHECK(*braced == *guid);

    CHECK(!Guid::parse(u"not-a-guid").has_value());
    CHECK(!Guid::parse(u"6f4b8e2a-1c3d-4e5f-8a9b-0c1d2e3f4a5").has_value());
}

V8_TEST(guid_generate_is_v4_and_unique) {
    const Guid first = Guid::generate();
    const Guid second = Guid::generate();
    CHECK(!first.isNull());
    CHECK(first != second);
    CHECK_EQ(static_cast<int>(first.bytes()[6] & 0xF0), 0x40);
    CHECK_EQ(static_cast<int>(first.bytes()[8] & 0xC0), 0x80);
}

V8_TEST(decimal_parse_and_format) {
    std::u16string error;
    const auto value = Decimal::parse(u"123.450", &error);
    CHECK(value.has_value());
    CHECK_EQ(value->toString(), u"123.45");
    CHECK_EQ(value->scale(), 2);
    CHECK_EQ(Decimal::fromInteger(42).toString(), u"42");
    CHECK_EQ(Decimal::fromInteger(-7).toString(), u"-7");

    CHECK(Decimal::parse(u"1.", &error).has_value() == false);
    CHECK(Decimal::parse(u".5", &error).has_value() == false);
    CHECK(Decimal::parse(u"12,5", &error).has_value() == false);
    CHECK(Decimal::parse(u"", &error).has_value() == false);
}

V8_TEST(decimal_arithmetic_is_exact) {
    const auto one = Decimal::parse(u"0.1").value();
    const auto two = Decimal::parse(u"0.2").value();
    CHECK_EQ((one + two).toString(), u"0.3");

    CHECK_EQ((Decimal::fromInteger(2) * Decimal::fromInteger(3)).toString(), u"6");
    CHECK_EQ((Decimal::fromInteger(1) / Decimal::fromInteger(4)).toString(), u"0.25");
    CHECK_EQ((Decimal::fromInteger(10) - Decimal::fromInteger(3)).toString(), u"7");
}

V8_TEST(decimal_rounding_half_away_from_zero) {
    const auto positive = Decimal::parse(u"1.25").value();
    CHECK_EQ(positive.rounded(1).toString(), u"1.3");

    const auto negative = Decimal::parse(u"-1.25").value();
    CHECK_EQ(negative.rounded(1).toString(), u"-1.3");

    CHECK_EQ(Decimal::parse(u"1234.5").value().rounded(-2).toString(), u"1200");
    CHECK_EQ(Decimal::parse(u"1.99").value().truncated().toString(), u"1");
}

V8_TEST(utf16_utf8_round_trip) {
    const std::u16string text = u"Привет, мир! 🚀";
    const std::string encoded = v8::base::toUtf8(text);
    CHECK_EQ(v8::base::fromUtf8(encoded), text);
    CHECK_EQ(v8::base::fromUtf8("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"), u"Привет");
}

V8_TEST(string_helpers) {
    CHECK(v8::base::equalsIgnoreCase(u"Ёлка", u"ёлка"));
    CHECK(v8::base::equalsIgnoreCase(u"Hello", u"HELLO"));
    CHECK(!v8::base::equalsIgnoreCase(u"Hello", u"Help"));
    CHECK_EQ(v8::base::trim(u"  текст \t"), u"текст");
    CHECK_EQ(v8::base::trim(u"\u00A0текст\u00A0"), u"текст");
}
