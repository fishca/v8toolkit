#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace v8::storage {

struct Field;
class Table;

/// Width in bytes of the sort-key part of a field, NULL flag excluded.
std::uint32_t fieldKeyWidth(const Field& field);

/// Encodes one field value the way the platform stores it inside an index
/// key.  `raw` is the field bytes exactly as they are stored in the record
/// (including the NULL flag of a nullable field).
bool encodeFieldKey(const Table& table, const Field& field, std::span<const std::uint8_t> raw,
                    std::vector<std::uint8_t>& out, std::u16string* error);

/// Builds the complete key of one physical record for the given index.
/// The result is padded with zero bytes up to `keyLength`; a key that does not
/// fit produces an error, never a truncated key.
bool encodeIndexKey(const Table& table, const std::vector<std::u16string>& fieldNames,
                    std::span<const std::uint8_t> record, std::uint32_t keyLength,
                    std::vector<std::uint8_t>& out, std::u16string* error);

} // namespace v8::storage
