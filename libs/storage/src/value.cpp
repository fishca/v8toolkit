#include "v8/storage/bytes.h"
#include "v8/storage/database.h"

namespace v8::storage {

std::u16string Value::presentation() const {
    switch (kind) {
    case ValueKind::Null:
        return {};
    case ValueKind::Boolean:
        return boolean ? u"true" : u"false";
    case ValueKind::Number:
    case ValueKind::String:
    case ValueKind::DateTime:
    case ValueKind::Version:
    case ValueKind::Guid:
        return text;
    case ValueKind::Binary:
        // 1C prints binary values as a hexadecimal string without a prefix.
        return toHexLower(bytes);
    case ValueKind::Memo:
        return u"{MEMO}";
    case ValueKind::Text:
        return u"{TEXT}";
    case ValueKind::Image:
        return u"{IMAGE}";
    }
    return {};
}

} // namespace v8::storage
