#pragma once

#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "v8/base/decimal.h"

namespace v8::bsl {

struct Array;
struct Structure;
class Value;

using ArrayPtr = std::shared_ptr<Array>;
using StructurePtr = std::shared_ptr<Structure>;

/// Date without a time zone and with one-second resolution, like 1C dates.
struct Date {
    int year = 1;
    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
    int second = 0;

    /// Accepts 8, 12 or 14 digits ('ГГГГММДД', 'ГГГГММДДЧЧММ',
    /// 'ГГГГММДДЧЧММСС') with optional separators `-`, `:`, `,`, `T` or a
    /// space, so `'2023-12-31'` and `'20231231'` mean the same date.  The
    /// lexer checks the shape first; this validates the actual calendar.
    static std::optional<Date> parseLiteral(std::u16string_view text);

    std::u16string toString() const;

    bool operator==(const Date&) const = default;
    std::strong_ordering operator<=>(const Date&) const = default;
};

class Value {
public:
    enum class Type { Undefined, Null, Boolean, Number, String, Date, Array, Structure };

    Value();

    static Value undefined();
    static Value null();
    static Value boolean(bool value);
    static Value number(base::Decimal value);
    static Value string(std::u16string value);
    static Value date(Date value);
    static Value array(ArrayPtr value);
    static Value structure(StructurePtr value);

    Type type() const;
    bool isUndefined() const {
        return type() == Type::Undefined;
    }
    bool isNull() const {
        return type() == Type::Null;
    }

    bool asBoolean() const;
    const base::Decimal& asNumber() const;
    const std::u16string& asString() const;
    const Date& asDate() const;
    ArrayPtr asArray() const;
    StructurePtr asStructure() const;

    /// Russian type name used in diagnostics: "Число", "Строка", ...
    std::u16string typeName() const;

    /// User-visible representation used by Строка() and concatenation.
    std::u16string toString() const;

private:
    struct NullTag {
        bool operator==(const NullTag&) const = default;
    };

    using Storage = std::variant<std::monostate, NullTag, bool, base::Decimal, std::u16string, Date,
                                 ArrayPtr, StructurePtr>;

    Storage data_;
};

struct Array {
    std::vector<Value> items;
};

struct Structure {
    std::vector<std::pair<std::u16string, Value>> fields;

    const Value* find(std::u16string_view key) const;
    Value* find(std::u16string_view key);
    void set(std::u16string key, Value value);
};

} // namespace v8::bsl
