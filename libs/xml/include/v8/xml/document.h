#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "v8/base/diagnostic.h"
#include "v8/xml/node.h"

namespace v8::xml {

/// A parsed XML document with lossless round-trip.
///
/// `parse` accepts the whole file text (UTF-16, per ADR-0002) and returns
/// `std::nullopt` on a well-formedness error; recoverable problems (an unknown
/// entity reference, a duplicate attribute) are reported to the sink and the
/// document is still produced.  `serialize()` on an unmodified document returns
/// the input text unchanged, byte for byte.
class XmlDocument {
public:
    XmlDocument();

    static std::optional<XmlDocument> parse(std::u16string_view text,
                                            base::DiagnosticSink* sink = nullptr);

    /// Invisible root node holding the declaration, comments, DOCTYPE and the
    /// root element.
    Node& root() {
        return *root_;
    }
    const Node& root() const {
        return *root_;
    }

    /// The single root element, or nullptr for an empty document.
    Node* documentElement() const;

    std::u16string serialize() const;

    /// True when any node was modified or added.
    bool isDirty() const;

    /// The file started with a UTF-8/UTF-16 byte order mark.
    bool hasByteOrderMark() const {
        return bom_;
    }
    void setByteOrderMark(bool bom) {
        bom_ = bom;
    }

    /// UTF-8 helpers: EDT projects are UTF-8, the toolkit works in UTF-16.
    static std::optional<XmlDocument> parseUtf8(std::string_view bytes,
                                                base::DiagnosticSink* sink = nullptr);
    std::string serializeUtf8() const;

private:
    friend class detailParser;

    std::unique_ptr<Node> root_;
    bool bom_ = false;
};

} // namespace v8::xml
