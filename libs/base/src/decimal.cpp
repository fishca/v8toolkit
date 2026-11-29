#include "v8/base/decimal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace v8::base {
namespace {

constexpr std::int64_t kPow10[Decimal::kMaxScale + 1] = {
    1LL,
    10LL,
    100LL,
    1000LL,
    10000LL,
    100000LL,
    1000000LL,
    10000000LL,
    100000000LL,
    1000000000LL,
    10000000000LL,
    100000000000LL,
    1000000000000LL,
    10000000000000LL,
    100000000000000LL,
    1000000000000000LL,
    10000000000000000LL,
    100000000000000000LL,
    1000000000000000000LL,
};

std::int64_t pow10(int exponent) {
    if (exponent < 0 || exponent > Decimal::kMaxScale) {
        throw std::overflow_error("Слишком большой порядок числа");
    }
    return kPow10[exponent];
}

std::int64_t addChecked(std::int64_t lhs, std::int64_t rhs) {
    constexpr std::int64_t max = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t min = std::numeric_limits<std::int64_t>::min();
    if (rhs > 0 && lhs > max - rhs) {
        throw std::overflow_error("Переполнение при сложении чисел");
    }
    if (rhs < 0 && lhs < min - rhs) {
        throw std::overflow_error("Переполнение при сложении чисел");
    }
    return lhs + rhs;
}

std::int64_t subChecked(std::int64_t lhs, std::int64_t rhs) {
    constexpr std::int64_t max = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t min = std::numeric_limits<std::int64_t>::min();
    if (rhs > 0 && lhs < min + rhs) {
        throw std::overflow_error("Переполнение при вычитании чисел");
    }
    if (rhs < 0 && lhs > max + rhs) {
        throw std::overflow_error("Переполнение при вычитании чисел");
    }
    return lhs - rhs;
}

std::int64_t mulChecked(std::int64_t lhs, std::int64_t rhs) {
    constexpr std::int64_t max = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t min = std::numeric_limits<std::int64_t>::min();

    if (lhs == 0 || rhs == 0) {
        return 0;
    }
    if (lhs > 0 && rhs > 0 && lhs > max / rhs) {
        throw std::overflow_error("Переполнение при умножении чисел");
    }
    if (lhs > 0 && rhs < 0 && rhs < min / lhs) {
        throw std::overflow_error("Переполнение при умножении чисел");
    }
    if (lhs < 0 && rhs > 0 && lhs < min / rhs) {
        throw std::overflow_error("Переполнение при умножении чисел");
    }
    if (lhs < 0 && rhs < 0 && lhs < max / rhs) {
        throw std::overflow_error("Переполнение при умножении чисел");
    }
    return lhs * rhs;
}

std::int64_t mulPow10(std::int64_t value, int exponent) {
    if (value == 0 || exponent == 0) {
        return value;
    }
    return mulChecked(value, pow10(exponent));
}

std::int64_t magnitude(std::int64_t value) {
    if (value == std::numeric_limits<std::int64_t>::min()) {
        throw std::overflow_error("Переполнение при работе с числом");
    }
    return value < 0 ? -value : value;
}

std::int64_t roundDiv(std::int64_t value, std::int64_t positiveDivisor) {
    if (positiveDivisor <= 0) {
        throw std::invalid_argument("Делитель должен быть положительным");
    }
    const bool negative = value < 0;
    const std::uint64_t absolute = negative ? static_cast<std::uint64_t>(-(value + 1)) + 1U
                                            : static_cast<std::uint64_t>(value);
    const std::uint64_t divisor = static_cast<std::uint64_t>(positiveDivisor);
    std::uint64_t quotient = absolute / divisor;
    const std::uint64_t remainder = absolute % divisor;
    if (remainder * 2U >= divisor) {
        ++quotient;
    }
    if (quotient > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw std::overflow_error("Переполнение при делении чисел");
    }
    const std::int64_t signedQuotient = static_cast<std::int64_t>(quotient);
    return negative ? -signedQuotient : signedQuotient;
}

std::u16string asciiToU16(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

} // namespace

Decimal::Decimal(std::int64_t mantissa, int scale) : mantissa_(mantissa), scale_(scale) {
    if (scale_ < 0 || scale_ > kMaxScale) {
        throw std::invalid_argument("Недопустимое количество знаков после запятой");
    }
    normalize();
}

void Decimal::normalize() {
    while (scale_ > 0 && mantissa_ % 10 == 0) {
        mantissa_ /= 10;
        --scale_;
    }
    if (mantissa_ == 0) {
        scale_ = 0;
    }
}

Decimal Decimal::fromInteger(std::int64_t value) {
    return Decimal(value, 0);
}

std::optional<Decimal> Decimal::parse(std::u16string_view text, std::u16string* error) {
    const auto fail = [&](std::u16string message) -> std::optional<Decimal> {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return std::nullopt;
    };

    if (text.empty()) {
        return fail(u"Пустое числовое значение");
    }

    std::size_t index = 0;
    bool negative = false;
    if (text[index] == u'+' || text[index] == u'-') {
        negative = text[index] == u'-';
        ++index;
    }

    std::int64_t mantissa = 0;
    int scale = 0;
    bool anyDigit = false;
    bool sawDot = false;

    for (; index < text.size(); ++index) {
        const char16_t ch = text[index];
        if (ch >= u'0' && ch <= u'9') {
            if (sawDot) {
                if (scale >= kMaxScale) {
                    return fail(u"Слишком много знаков после запятой");
                }
                ++scale;
            }
            const int digit = static_cast<int>(ch - u'0');
            if (mantissa > (std::numeric_limits<std::int64_t>::max() - digit) / 10) {
                return fail(u"Слишком большое число");
            }
            mantissa = mantissa * 10 + digit;
            anyDigit = true;
        } else if (ch == u'.' && !sawDot) {
            if (!anyDigit) {
                return fail(u"Ожидалась цифра перед десятичной точкой");
            }
            sawDot = true;
        } else {
            return fail(u"Недопустимый символ в числе");
        }
    }

    if (!anyDigit) {
        return fail(u"Число не содержит цифр");
    }
    if (sawDot && scale == 0) {
        return fail(u"Некорректная дробная часть числа");
    }

    return Decimal(negative ? -mantissa : mantissa, scale);
}

int Decimal::sign() const {
    if (mantissa_ == 0) {
        return 0;
    }
    return mantissa_ > 0 ? 1 : -1;
}

std::u16string Decimal::toString() const {
    if (mantissa_ == 0) {
        return u"0";
    }

    const bool negative = mantissa_ < 0;
    const std::uint64_t absolute = negative ? static_cast<std::uint64_t>(-(mantissa_ + 1)) + 1U
                                            : static_cast<std::uint64_t>(mantissa_);
    const std::string digits = std::to_string(absolute);

    std::u16string result;
    if (negative) {
        result.push_back(u'-');
    }

    if (scale_ == 0) {
        result += asciiToU16(digits);
        return result;
    }

    const std::size_t fractionSize = static_cast<std::size_t>(scale_);
    if (digits.size() <= fractionSize) {
        result += u"0.";
        result.append(fractionSize - digits.size(), u'0');
        result += asciiToU16(digits);
    } else {
        const std::size_t integerSize = digits.size() - fractionSize;
        result += asciiToU16(digits.substr(0, integerSize));
        result.push_back(u'.');
        result += asciiToU16(digits.substr(integerSize));
    }
    return result;
}

double Decimal::toDouble() const {
    return static_cast<double>(mantissa_) / std::pow(10.0, static_cast<double>(scale_));
}

Decimal Decimal::abs() const {
    return Decimal(magnitude(mantissa_), scale_);
}

Decimal Decimal::truncated() const {
    if (scale_ == 0) {
        return *this;
    }
    return Decimal(mantissa_ / pow10(scale_), 0);
}

Decimal Decimal::operator-() const {
    if (mantissa_ == std::numeric_limits<std::int64_t>::min()) {
        throw std::overflow_error("Переполнение при изменении знака числа");
    }
    return Decimal(-mantissa_, scale_);
}

Decimal Decimal::rounded(int digits) const {
    if (digits >= scale_) {
        return *this;
    }
    const int dropped = scale_ - digits;
    if (dropped > kMaxScale) {
        throw std::overflow_error("Слишком большая разрядность округления");
    }
    const std::int64_t factor = pow10(dropped);
    const std::int64_t roundedMantissa = mulChecked(roundDiv(mantissa_, factor), factor);
    return Decimal(roundedMantissa, scale_);
}

Decimal operator+(const Decimal& lhs, const Decimal& rhs) {
    const int scale = std::max(lhs.scale_, rhs.scale_);
    const std::int64_t left = mulPow10(lhs.mantissa_, scale - lhs.scale_);
    const std::int64_t right = mulPow10(rhs.mantissa_, scale - rhs.scale_);
    return Decimal(addChecked(left, right), scale);
}

Decimal operator-(const Decimal& lhs, const Decimal& rhs) {
    const int scale = std::max(lhs.scale_, rhs.scale_);
    const std::int64_t left = mulPow10(lhs.mantissa_, scale - lhs.scale_);
    const std::int64_t right = mulPow10(rhs.mantissa_, scale - rhs.scale_);
    return Decimal(subChecked(left, right), scale);
}

Decimal operator*(const Decimal& lhs, const Decimal& rhs) {
    if (lhs.mantissa_ == 0 || rhs.mantissa_ == 0) {
        return Decimal(0, 0);
    }
    if (lhs.scale_ + rhs.scale_ > Decimal::kMaxScale) {
        throw std::overflow_error("Слишком много знаков после запятой в произведении");
    }
    return Decimal(mulChecked(lhs.mantissa_, rhs.mantissa_), lhs.scale_ + rhs.scale_);
}

Decimal operator/(const Decimal& lhs, const Decimal& rhs) {
    if (rhs.mantissa_ == 0) {
        throw std::domain_error("Деление на ноль");
    }
    if (lhs.mantissa_ == 0) {
        return Decimal(0, 0);
    }

    // M0 keeps ten fractional digits for division, which is enough for the
    // subset of the language implemented today.  The exact 1C division
    // semantics are part of the compatibility test suite (ADR-0003).
    constexpr int resultScale = 10;
    const int exponent = rhs.scale_ + resultScale - lhs.scale_;
    std::int64_t numerator = lhs.mantissa_;
    std::int64_t denominator = rhs.mantissa_;
    if (exponent >= 0) {
        numerator = mulPow10(numerator, exponent);
    } else {
        denominator = mulPow10(denominator, -exponent);
    }
    return Decimal(roundDiv(numerator, denominator), resultScale);
}

bool operator==(const Decimal& lhs, const Decimal& rhs) {
    return (lhs <=> rhs) == 0;
}

std::strong_ordering operator<=>(const Decimal& lhs, const Decimal& rhs) {
    const int scale = std::max(lhs.scale_, rhs.scale_);
    try {
        const std::int64_t left = mulPow10(lhs.mantissa_, scale - lhs.scale_);
        const std::int64_t right = mulPow10(rhs.mantissa_, scale - rhs.scale_);
        if (left < right) {
            return std::strong_ordering::less;
        }
        if (left > right) {
            return std::strong_ordering::greater;
        }
        return std::strong_ordering::equal;
    } catch (const std::overflow_error&) {
        // Extremely large operands cannot be aligned in 64 bits.  Comparing
        // the binary approximation keeps ordering usable; exact comparison
        // moves to the arbitrary-precision implementation (ADR-0003).
        const long double left = static_cast<long double>(lhs.toDouble());
        const long double right = static_cast<long double>(rhs.toDouble());
        if (left < right) {
            return std::strong_ordering::less;
        }
        if (left > right) {
            return std::strong_ordering::greater;
        }
        return std::strong_ordering::equal;
    }
}

} // namespace v8::base
