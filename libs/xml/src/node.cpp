#include "v8/xml/node.h"

#include <utility>

namespace v8::xml {
namespace {

void appendEscaped(std::u16string& out, std::u16string_view value, bool attribute) {
    for (const char16_t ch : value) {
        switch (ch) {
        case u'&':
            out += u"&amp;";
            break;
        case u'<':
            out += u"&lt;";
            break;
        case u'>':
            out += u"&gt;";
            break;
        case u'"':
            if (attribute) {
                out += u"&quot;";
            } else {
                out += ch;
            }
            break;
        case u'\r':
            // A literal CR would be normalised to LF on the next parse.
            out += u"&#13;";
            break;
        default:
            out += ch;
            break;
        }
    }
}

void appendMarkup(std::u16string& out, const Node& node);

void appendElement(std::u16string& out, const Node& node) {
    out += u'<';
    out += node.name();
    for (const Attribute& attribute : node.attributes()) {
        if (!attribute.isDirty()) {
            out += attribute.raw;
            continue;
        }
        out += u' ';
        out += attribute.name;
        out += u'=';
        out += attribute.quote;
        appendEscaped(out, attribute.value, true);
        out += attribute.quote;
    }

    const auto& children = node.children();
    out += node.openSuffixSource();
    if (children.empty() && node.emptyTag()) {
        out += u"/>";
        return;
    }
    out += u'>';
    for (const auto& child : children) {
        appendMarkup(out, *child);
    }
    out += u"</";
    out += node.name();
    out += node.closeSuffixSource();
    out += u'>';
}

void appendMarkup(std::u16string& out, const Node& node) {
    if (!node.isDirty() && node.hasSource()) {
        out += node.rawSource();
        return;
    }

    switch (node.kind()) {
    case NodeKind::Document:
        for (const auto& child : node.children()) {
            appendMarkup(out, *child);
        }
        break;
    case NodeKind::Element:
        appendElement(out, node);
        break;
    case NodeKind::Text:
        appendEscaped(out, node.value(), false);
        break;
    case NodeKind::CData:
        out += u"<![CDATA[";
        out += node.value();
        out += u"]]>";
        break;
    case NodeKind::Comment:
        out += u"<!--";
        out += node.value();
        out += u"-->";
        break;
    case NodeKind::ProcessingInstruction:
        out += u"<?";
        out += node.name();
        if (!node.value().empty()) {
            out += u' ';
            out += node.value();
        }
        out += u"?>";
        break;
    case NodeKind::Doctype:
        out += u"<!DOCTYPE ";
        out += node.value();
        out += u'>';
        break;
    }
}

} // namespace

Node::Node(NodeKind kind) : kind_(kind) {}

void Node::touch() {
    for (Node* node = this; node != nullptr && !node->dirty_; node = node->parent_) {
        node->dirty_ = true;
    }
}

void Node::setTextContent(std::u16string text) {
    for (auto it = children_.begin(); it != children_.end();) {
        const NodeKind kind = (*it)->kind_;
        if (kind == NodeKind::Text || kind == NodeKind::CData) {
            it = children_.erase(it);
        } else {
            ++it;
        }
    }
    if (text.empty()) {
        touch();
        return;
    }
    appendText(std::move(text));
}

void Node::setName(std::u16string name) {
    if (name_ == name) {
        return;
    }
    name_ = std::move(name);
    touch();
}

std::u16string Node::localName() const {
    const auto colon = name_.find(u':');
    return colon == std::u16string::npos ? name_ : name_.substr(colon + 1);
}

std::u16string Node::prefix() const {
    const auto colon = name_.find(u':');
    return colon == std::u16string::npos ? std::u16string() : name_.substr(0, colon);
}

void Node::setValue(std::u16string value) {
    if (value_ == value) {
        return;
    }
    value_ = std::move(value);
    touch();
}

const Attribute* Node::attribute(std::u16string_view name) const {
    for (const Attribute& attribute : attributes_) {
        if (attribute.name == name) {
            return &attribute;
        }
    }
    return nullptr;
}

bool Node::hasAttribute(std::u16string_view name) const {
    return attribute(name) != nullptr;
}

std::u16string Node::attributeValue(std::u16string_view name,
                                    std::u16string_view fallback) const {
    const Attribute* found = attribute(name);
    return found != nullptr ? found->value : std::u16string(fallback);
}

void Node::setAttribute(std::u16string name, std::u16string value) {
    for (Attribute& attribute : attributes_) {
        if (attribute.name != name) {
            continue;
        }
        if (attribute.value == value && !attribute.modified) {
            return;
        }
        attribute.value = std::move(value);
        attribute.modified = true;
        touch();
        return;
    }

    Attribute added;
    added.name = std::move(name);
    added.value = std::move(value);
    added.modified = true;
    attributes_.push_back(std::move(added));
    touch();
}

bool Node::removeAttribute(std::u16string_view name) {
    for (auto it = attributes_.begin(); it != attributes_.end(); ++it) {
        if (it->name != name) {
            continue;
        }
        attributes_.erase(it);
        touch();
        return true;
    }
    return false;
}

Node* Node::child(std::u16string_view name) const {
    for (const auto& child : children_) {
        if (child->isElement() && child->name_ == name) {
            return child.get();
        }
    }
    return nullptr;
}

Node* Node::childLocal(std::u16string_view localName) const {
    for (const auto& child : children_) {
        if (child->isElement() && child->localName() == localName) {
            return child.get();
        }
    }
    return nullptr;
}

std::vector<Node*> Node::childrenNamed(std::u16string_view name) const {
    std::vector<Node*> found;
    for (const auto& child : children_) {
        if (child->isElement() && child->name_ == name) {
            found.push_back(child.get());
        }
    }
    return found;
}

std::u16string Node::childValue(std::u16string_view name) const {
    const Node* found = child(name);
    return found != nullptr ? found->textContent() : std::u16string();
}

std::u16string Node::textContent() const {
    std::u16string text;
    for (const auto& child : children_) {
        if (child->kind_ == NodeKind::Text || child->kind_ == NodeKind::CData) {
            text += child->value_;
        } else if (child->isElement()) {
            text += child->textContent();
        }
    }
    return text;
}

Node* Node::appendChild(std::unique_ptr<Node> child) {
    if (!child) {
        return nullptr;
    }
    child->parent_ = this;
    Node* raw = child.get();
    children_.push_back(std::move(child));
    touch();
    return raw;
}

Node* Node::insertChild(std::size_t index, std::unique_ptr<Node> child) {
    if (!child) {
        return nullptr;
    }
    if (index > children_.size()) {
        index = children_.size();
    }
    child->parent_ = this;
    Node* raw = child.get();
    children_.insert(children_.begin() + static_cast<std::ptrdiff_t>(index),
                     std::move(child));
    touch();
    return raw;
}

Node& Node::insertElement(std::size_t index, std::u16string name) {
    auto element = std::make_unique<Node>(NodeKind::Element);
    element->name_ = std::move(name);
    return *insertChild(index, std::move(element));
}

bool Node::moveChild(Node* child, int offset) {
    if (child == nullptr || offset == 0) {
        return false;
    }
    std::size_t index = children_.size();
    for (std::size_t i = 0; i < children_.size(); ++i) {
        if (children_[i].get() == child) {
            index = i;
            break;
        }
    }
    if (index == children_.size()) {
        return false;
    }
    const int direction = offset > 0 ? 1 : -1;
    int target = static_cast<int>(index) + direction;
    while (target >= 0 && target < static_cast<int>(children_.size()) &&
           children_[static_cast<std::size_t>(target)]->kind() != NodeKind::Element) {
        target += direction;
    }
    if (target < 0 || target >= static_cast<int>(children_.size()) ||
        children_[static_cast<std::size_t>(target)]->kind() != NodeKind::Element) {
        return false;
    }
    std::swap(children_[index], children_[static_cast<std::size_t>(target)]);
    touch();
    return true;
}

Node& Node::appendElement(std::u16string name) {
    auto element = std::make_unique<Node>(NodeKind::Element);
    element->name_ = std::move(name);
    return *appendChild(std::move(element));
}

Node& Node::appendText(std::u16string text) {
    auto node = std::make_unique<Node>(NodeKind::Text);
    node->value_ = std::move(text);
    return *appendChild(std::move(node));
}

Node& Node::appendComment(std::u16string text) {
    auto node = std::make_unique<Node>(NodeKind::Comment);
    node->value_ = std::move(text);
    return *appendChild(std::move(node));
}

Node& Node::setChildValue(std::u16string name, std::u16string value) {
    Node* existing = child(name);
    if (existing == nullptr) {
        Node& element = appendElement(std::move(name));
        element.appendText(std::move(value));
        return element;
    }

    for (auto& child : existing->children_) {
        if (child->kind_ == NodeKind::Text || child->kind_ == NodeKind::CData) {
            child->setValue(std::move(value));
            return *existing;
        }
    }
    existing->appendText(std::move(value));
    return *existing;
}

bool Node::removeChild(Node* child) {
    for (auto it = children_.begin(); it != children_.end(); ++it) {
        if (it->get() != child) {
            continue;
        }
        children_.erase(it);
        touch();
        return true;
    }
    return false;
}

std::u16string serialize(const Node& node) {
    std::u16string out;
    appendMarkup(out, node);
    return out;
}

namespace escape {

std::u16string text(std::u16string_view value) {
    std::u16string out;
    appendEscaped(out, value, false);
    return out;
}

std::u16string attribute(std::u16string_view value) {
    std::u16string out;
    appendEscaped(out, value, true);
    return out;
}

} // namespace escape

} // namespace v8::xml
