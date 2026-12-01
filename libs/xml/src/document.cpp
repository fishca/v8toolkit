#include "v8/xml/document.h"

#include <cstddef>
#include <cstdint>
#include <utility>

#include "v8/base/string_utils.h"

namespace v8::xml {
namespace {

bool hasDirtyNode(const Node& node) {
    if (node.isDirty()) {
        return true;
    }
    for (const auto& child : node.children()) {
        if (hasDirtyNode(*child)) {
            return true;
        }
    }
    return false;
}

std::uint32_t readCodeUnit(std::string_view bytes, std::size_t index, bool bigEndian) {
    const auto low = static_cast<std::uint8_t>(bytes[index]);
    const auto high = static_cast<std::uint8_t>(bytes[index + 1]);
    return bigEndian ? (static_cast<std::uint32_t>(low) << 8) | high
                     : (static_cast<std::uint32_t>(high) << 8) | low;
}

/// UTF-16 source with a BOM (rare in EDT projects, common in old exports).
std::u16string fromUtf16(std::string_view bytes, bool bigEndian) {
    std::u16string text;
    text.reserve(bytes.size() / 2);
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        text += static_cast<char16_t>(readCodeUnit(bytes, i, bigEndian));
    }
    return text;
}

} // namespace

std::optional<XmlDocument> XmlDocument::parseUtf8(std::string_view bytes,
                                                  base::DiagnosticSink* sink) {
    bool bom = false;
    std::u16string text;

    if (bytes.size() >= 3 && static_cast<std::uint8_t>(bytes[0]) == 0xEF &&
        static_cast<std::uint8_t>(bytes[1]) == 0xBB &&
        static_cast<std::uint8_t>(bytes[2]) == 0xBF) {
        bom = true;
        bytes.remove_prefix(3);
        text = base::fromUtf8(bytes);
    } else if (bytes.size() >= 2 && static_cast<std::uint8_t>(bytes[0]) == 0xFF &&
               static_cast<std::uint8_t>(bytes[1]) == 0xFE) {
        bom = true;
        text = fromUtf16(bytes.substr(2), false);
    } else if (bytes.size() >= 2 && static_cast<std::uint8_t>(bytes[0]) == 0xFE &&
               static_cast<std::uint8_t>(bytes[1]) == 0xFF) {
        bom = true;
        text = fromUtf16(bytes.substr(2), true);
    } else {
        text = base::fromUtf8(bytes);
    }

    std::optional<XmlDocument> document = parse(text, sink);
    if (!document.has_value()) {
        return document;
    }
    document->bom_ = bom || document->bom_;
    return document;
}

std::string XmlDocument::serializeUtf8() const {
    return base::toUtf8(serialize());
}

bool XmlDocument::isDirty() const {
    return hasDirtyNode(*root_);
}

} // namespace v8::xml
