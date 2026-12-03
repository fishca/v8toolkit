#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/diagnostic.h"

namespace v8::xml {

/// Kind of a node in the document tree.
///
/// `Document` is the invisible root: its children are everything the file
/// contains — the XML declaration, comments, the DOCTYPE, whitespace between
/// top-level nodes and the root element (ADR-0004).
enum class NodeKind {
    Document,
    Element,
    Text,
    CData,
    Comment,
    ProcessingInstruction,
    Doctype,
};

/// One attribute of an element, kept in document order.
///
/// `raw` holds the exact source fragment including the whitespace before the
/// name, so a modified element still reproduces every untouched attribute
/// byte for byte.
struct Attribute {
    std::u16string name;
    std::u16string value; ///< entity references resolved
    char16_t quote = u'"';
    std::u16string raw;
    base::SourceSpan span;
    bool modified = false;

    bool isDirty() const {
        return modified || raw.empty();
    }
};

/// A node of a lossless XML tree.
///
/// The parser keeps the exact source text of every node (`raw`) together with
/// the token skeleton (open/close suffixes, attribute quoting).  An untouched
/// node serializes to its source; a modified node is regenerated from its
/// current state while untouched children still come from their source.  This
/// is what makes a round-trip of 1C:EDT files lossless (ADR-0004, ADR-0036).
class Node {
public:
    explicit Node(NodeKind kind = NodeKind::Element);

    NodeKind kind() const {
        return kind_;
    }
    bool isElement() const {
        return kind_ == NodeKind::Element;
    }
    bool isText() const {
        return kind_ == NodeKind::Text;
    }
    bool isDocument() const {
        return kind_ == NodeKind::Document;
    }

    /// Element name or processing-instruction target, as written (prefix kept).
    const std::u16string& name() const {
        return name_;
    }
    void setName(std::u16string name);

    /// Local part of the name («mdclass:Catalog» → «Catalog»).
    std::u16string localName() const;
    /// Namespace prefix of the name («mdclass:Catalog» → «mdclass»), empty if none.
    std::u16string prefix() const;

    /// Text, CDATA, comment or PI payload; empty for elements.
    const std::u16string& value() const {
        return value_;
    }
    void setValue(std::u16string value);

    // --- Attributes (elements only) ---

    const std::vector<Attribute>& attributes() const {
        return attributes_;
    }
    const Attribute* attribute(std::u16string_view name) const;
    bool hasAttribute(std::u16string_view name) const;
    std::u16string attributeValue(std::u16string_view name,
                                  std::u16string_view fallback = {}) const;
    void setAttribute(std::u16string name, std::u16string value);
    bool removeAttribute(std::u16string_view name);

    // --- Children ---

    const std::vector<std::unique_ptr<Node>>& children() const {
        return children_;
    }
    Node* parent() const {
        return parent_;
    }
    bool hasChildren() const {
        return !children_.empty();
    }

    /// First element child with this qualified name.
    Node* child(std::u16string_view name) const;
    /// First element child with this local name, whatever its prefix.
    Node* childLocal(std::u16string_view localName) const;
    std::vector<Node*> childrenNamed(std::u16string_view name) const;

    /// Text content of the first matching child («<name>Товары</name>»).
    std::u16string childValue(std::u16string_view name) const;

    /// All descendant text and CDATA, concatenated in document order.
    std::u16string textContent() const;

    Node* appendChild(std::unique_ptr<Node> child);
    /// Вставка в произвольную позицию: нужна для элементов формы, у которых
    /// порядок свойств задан схемой (`Title`, `Width`, `Visible`, …).
    Node* insertChild(std::size_t index, std::unique_ptr<Node> child);
    Node& insertElement(std::size_t index, std::u16string name);
    /// Переставляет элемент относительно соседних элементов (текстовые узлы
    /// между ними пропускаются).  Нужна для изменения порядка элементов формы.
    bool moveChild(Node* child, int offset);
    Node& appendElement(std::u16string name);
    Node& appendText(std::u16string text);
    Node& appendComment(std::u16string text);
    /// Creates a text child equal to `value`, or updates the existing one.
    Node& setChildValue(std::u16string name, std::u16string value);
    bool removeChild(Node* child);

    // --- Source information ---

    const base::SourceSpan& span() const {
        return span_;
    }
    bool isDirty() const {
        return dirty_;
    }
    void markDirty() {
        touch();
    }

    /// Replaces text and CDATA children with a single text node.
    void setTextContent(std::u16string text);

    /// True when the node came from source text and can be emitted verbatim.
    bool hasSource() const {
        return !raw_.empty();
    }
    const std::u16string& rawSource() const {
        return raw_;
    }
    /// The source wrote «<x/>» rather than «<x></x>».
    bool emptyTag() const {
        return emptyTag_;
    }
    /// Whitespace between the last attribute and «>» / «/>».
    const std::u16string& openSuffixSource() const {
        return openSuffix_;
    }
    /// Whitespace inside the closing tag before «>».
    const std::u16string& closeSuffixSource() const {
        return closeSuffix_;
    }

private:
    friend class detailParser;

    /// Marks this node and its ancestors for regeneration: a modified child
    /// makes the parent's cached source stale.
    void touch();

    NodeKind kind_;
    std::u16string name_;
    std::u16string value_;
    std::vector<Attribute> attributes_;
    std::vector<std::unique_ptr<Node>> children_;
    Node* parent_ = nullptr;
    base::SourceSpan span_;
    std::u16string raw_;
    std::u16string openSuffix_;  ///< whitespace between the last attribute and «>»
    std::u16string closeSuffix_; ///< whitespace inside the closing tag before «>»
    bool emptyTag_ = false;      ///< the source wrote «<x/>»
    bool dirty_ = true;          ///< freshly created nodes are always regenerated
};

std::u16string serialize(const Node& node);

namespace escape {

std::u16string text(std::u16string_view value);
std::u16string attribute(std::u16string_view value);

} // namespace escape

} // namespace v8::xml
