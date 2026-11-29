#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace v8::base {

/// Fixed-point decimal number.
///
/// Design notes:
///  * 1C numbers are decimal, never binary floating point, so the core must not
///    use `double` for language arithmetic.
///  * The M0 implementation stores a signed 64-bit mantissa and a scale in
///    [0, 18].  This covers 18 significant digits and is deliberate: the
///    interface is stable, while the storage will be replaced by an arbitrary
///    precision decimal (up to the platform limit) in M2.  See ADR-0003.
///  * Arithmetic that cannot be represented exactly throws std::overflow_error
///    instead of silently losing precision.  The interpreter turns that into a
///    normal runtime error.
class Decimal {
public:
    static constexpr int kMaxScale = 18;

    Decimal() = default;

    static Decimal fromInteger(std::int64_t value);

    /// Parses [+-]digits[.digits].  An empty fraction ("1.") is rejected.
    /// On failure returns nullopt and, when `error` is provided, fills it.
    static std::optional<Decimal> parse(std::u16string_view text, std::u16string* error = nullptr);

    std::int64_t mantissa() const {
        return mantissa_;
    }
    int scale() const {
        return scale_;
    }
    bool isZero() const {
        return mantissa_ == 0;
    }

    /// -1, 0 or 1.
    int sign() const;

    /// Canonical text: no trailing fractional zeros, '.' as separator.
    std::u16string toString() const;
    double toDouble() const;

    Decimal abs() const;
    Decimal truncated() const;
    Decimal operator-() const;

    /// Rounds to `digits` fractional digits (digits may be negative, rounding
    /// to tens/hundreds/...).  Half away from zero, which matches the default
    /// 1C rounding mode and is the only mode implemented in M0.
    Decimal rounded(int digits) const;

    friend Decimal operator+(const Decimal& lhs, const Decimal& rhs);
    friend Decimal operator-(const Decimal& lhs, const Decimal& rhs);
    friend Decimal operator*(const Decimal& lhs, const Decimal& rhs);
    friend Decimal operator/(const Decimal& lhs, const Decimal& rhs);

    friend bool operator==(const Decimal& lhs, const Decimal& rhs);
    friend std::strong_ordering operator<=>(const Decimal& lhs, const Decimal& rhs);

private:
    Decimal(std::int64_t mantissa, int scale);

    void normalize();

    std::int64_t mantissa_ = 0;
    int scale_ = 0;
};

} // namespace v8::base
