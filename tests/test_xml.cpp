#include <string>

#include "test_framework.h"
#include "v8/base/diagnostic.h"
#include "v8/xml/document.h"

namespace {

using v8::xml::Node;
using v8::xml::NodeKind;
using v8::xml::XmlDocument;

/// A cut of a real 1C:EDT Configuration.mdo: declaration, namespace prefixes,
/// comments, an entity reference, CDATA and mixed whitespace.
const std::u16string_view kEdtSample = uR"(<?xml version="1.0" encoding="UTF-8"?>
<!-- Сгенерировано 1C:EDT 2024.2 -->
<mdclass:Configuration xmlns:mdclass="http://g5.1c.ru/v8/dt/metadata/mdclass"
                       xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance"
                       uuid="0f2d3c8a-1a50-4f8e-9a52-0d3f0b7f1f11">
	<name>Демонстрационная</name>
	<synonym>
		<key>ru</key>
		<value>Демонстрационная &amp; учебная</value>
	</synonym>
	<compatibilityMode>8.3.24</compatibilityMode>
	<defaultRunMode>ManagedApplication</defaultRunMode>
	<childObjects>
		<catalog>Товары</catalog>
		<catalog>Контрагенты</catalog>
	</childObjects>
	<script><![CDATA[ Если a < b Тогда ]]> </script>
</mdclass:Configuration>
)";

std::u16string parseOk(std::u16string_view text, XmlDocument& document, bool& ok) {
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(text, &sink);
    ok = parsed.has_value() && !sink.hasErrors();
    if (parsed.has_value()) {
        document = std::move(*parsed);
    }
    return document.serialize();
}

} // namespace

V8_TEST(xml_round_trip_is_byte_exact) {
    bool ok = false;
    XmlDocument document;
    const std::u16string out = parseOk(kEdtSample, document, ok);
    CHECK(ok);
    CHECK_EQ(out, std::u16string(kEdtSample));
    CHECK(!document.isDirty());
}

V8_TEST(xml_reads_edt_structure) {
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(kEdtSample, &sink);
    CHECK(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }

    Node* root = parsed->documentElement();
    CHECK(root != nullptr);
    if (root == nullptr) {
        return;
    }

    CHECK_EQ(root->name(), std::u16string(u"mdclass:Configuration"));
    CHECK_EQ(root->localName(), std::u16string(u"Configuration"));
    CHECK_EQ(root->prefix(), std::u16string(u"mdclass"));
    CHECK_EQ(root->attributeValue(u"uuid"), std::u16string(u"0f2d3c8a-1a50-4f8e-9a52-0d3f0b7f1f11"));
    CHECK_EQ(root->attributeValue(u"missing", u"нет"), std::u16string(u"нет"));
    CHECK_EQ(root->attributes().size(), std::size_t{3});

    CHECK_EQ(root->childValue(u"name"), std::u16string(u"Демонстрационная"));
    CHECK_EQ(root->childValue(u"compatibilityMode"), std::u16string(u"8.3.24"));

    // Entities are resolved in the value, the source stays intact.
    Node* synonym = root->child(u"synonym");
    CHECK(synonym != nullptr);
    if (synonym != nullptr) {
        CHECK_EQ(synonym->childValue(u"value"), std::u16string(u"Демонстрационная & учебная"));
    }

    // CDATA is not entity-decoded.
    Node* script = root->child(u"script");
    CHECK(script != nullptr);
    if (script != nullptr) {
        CHECK_EQ(script->textContent(), std::u16string(u" Если a < b Тогда  "));
    }

    Node* childObjects = root->child(u"childObjects");
    CHECK(childObjects != nullptr);
    if (childObjects != nullptr) {
        const auto catalogs = childObjects->childrenNamed(u"catalog");
        CHECK_EQ(catalogs.size(), std::size_t{2});
        if (catalogs.size() == 2) {
            CHECK_EQ(catalogs[0]->textContent(), std::u16string(u"Товары"));
            CHECK_EQ(catalogs[1]->textContent(), std::u16string(u"Контрагенты"));
        }
    }

    // The declaration and the comment live at the document level.
    CHECK_EQ(parsed->root().children().size(), std::size_t{6});
}

V8_TEST(xml_attribute_edit_keeps_everything_else) {
    const std::u16string source = u"<a b=\"1\"  c='2' >\n  <d>текст</d>\n</a>";
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(source, &sink);
    CHECK(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }

    Node* root = parsed->documentElement();
    root->setAttribute(u"b", u"9 & 1");
    CHECK(parsed->isDirty());
    CHECK_EQ(parsed->serialize(),
             std::u16string(u"<a b=\"9 &amp; 1\"  c='2' >\n  <d>текст</d>\n</a>"));

    root->setAttribute(u"b", u"9 & 1");
    CHECK_EQ(parsed->serialize(),
             std::u16string(u"<a b=\"9 &amp; 1\"  c='2' >\n  <d>текст</d>\n</a>"));
}

V8_TEST(xml_append_child_to_empty_tag) {
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(u"<root><item x=\"1\"/></root>", &sink);
    CHECK(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }

    Node* item = parsed->documentElement()->child(u"item");
    CHECK(item != nullptr);
    if (item == nullptr) {
        return;
    }

    item->appendElement(u"value").appendText(u"a<b");
    CHECK_EQ(parsed->serialize(), std::u16string(u"<root><item x=\"1\"><value>a&lt;b</value></item></root>"));

    item->setChildValue(u"value", u"c");
    CHECK_EQ(parsed->serialize(), std::u16string(u"<root><item x=\"1\"><value>c</value></item></root>"));
}

V8_TEST(xml_remove_child_and_set_value) {
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(u"<r>\n  <a>1</a>\n  <b>2</b>\n</r>", &sink);
    CHECK(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }

    Node* root = parsed->documentElement();
    CHECK(root->removeChild(root->child(u"a")));
    CHECK(root->child(u"a") == nullptr);
    CHECK_EQ(parsed->serialize(), std::u16string(u"<r>\n  \n  <b>2</b>\n</r>"));

    root->child(u"b")->setTextContent(u"x>y");
    CHECK_EQ(parsed->serialize(), std::u16string(u"<r>\n  \n  <b>x&gt;y</b>\n</r>"));
}

V8_TEST(xml_creates_new_document_fragment) {
    XmlDocument document;
    Node* root = document.documentElement();
    CHECK(root == nullptr);

    Node& element = document.root().appendElement(u"Configuration");
    element.setAttribute(u"uuid", u"abc");
    element.appendElement(u"name").appendText(u"Новая");

    CHECK_EQ(document.serialize(), std::u16string(u"<Configuration uuid=\"abc\"><name>Новая</name></Configuration>"));
    CHECK(document.documentElement() != nullptr);
}

V8_TEST(xml_reports_structure_errors) {
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"<a><b></a>", &sink).has_value());
        CHECK(sink.hasErrors());
        CHECK_EQ(sink.diagnostics().size(), std::size_t{1});
        if (!sink.diagnostics().empty()) {
            CHECK_EQ(sink.diagnostics().front().span.begin.line, 1u);
            CHECK_EQ(sink.diagnostics().front().span.begin.column, 7u);
        }
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"<a><b></b>", &sink).has_value());
        CHECK(sink.hasErrors());
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"<a x=\"1\" x=\"2\"/>", &sink).has_value());
        CHECK(sink.hasErrors());
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"<a/><b/>", &sink).has_value());
        CHECK(sink.hasErrors());
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"<a x=1/>", &sink).has_value());
        CHECK(sink.hasErrors());
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"<a>\n", &sink).has_value());
        CHECK(sink.hasErrors());
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"", &sink).has_value());
        CHECK(sink.hasErrors());
    }
    {
        v8::base::DiagnosticSink sink;
        CHECK(!XmlDocument::parse(u"текст", &sink).has_value());
        CHECK(sink.hasErrors());
    }
}

V8_TEST(xml_unknown_entity_is_a_warning_and_survives) {
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(u"<r a=\"&nbsp;\">&copy; 2024</r>", &sink);
    CHECK(parsed.has_value());
    CHECK(!sink.hasErrors());
    CHECK_EQ(sink.diagnostics().size(), std::size_t{2});
    if (parsed.has_value()) {
        CHECK_EQ(parsed->serialize(), std::u16string(u"<r a=\"&nbsp;\">&copy; 2024</r>"));
        CHECK_EQ(parsed->documentElement()->attributeValue(u"a"), std::u16string(u"&nbsp;"));
    }
}

V8_TEST(xml_numeric_entities_decode) {
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(u"<r>&#1058;&#x43E;&#x43A;</r>", &sink);
    CHECK(parsed.has_value());
    if (parsed.has_value()) {
        CHECK_EQ(parsed->documentElement()->textContent(), std::u16string(u"Ток"));
        CHECK_EQ(parsed->serialize(), std::u16string(u"<r>&#1058;&#x43E;&#x43A;</r>"));
    }
}

V8_TEST(xml_doctype_internal_subset_round_trip) {
    const std::u16string source =
        u"<!DOCTYPE r [\n  <!ENTITY a \"b>c\">\n]>\n<r>&a;</r>";
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(source, &sink);
    CHECK(parsed.has_value());
    if (parsed.has_value()) {
        CHECK_EQ(parsed->serialize(), source);
    }
}

V8_TEST(xml_utf8_bom_round_trip) {
    const std::string bytes = "\xEF\xBB\xBF<?xml version=\"1.0\"?><r>\xD0\xA2</r>";
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parseUtf8(bytes, &sink);
    CHECK(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }
    CHECK(parsed->hasByteOrderMark());
    CHECK_EQ(parsed->serializeUtf8(), bytes);
}

V8_TEST(xml_utf16le_document_is_read) {
    // <?xml version="1.0"?><r>Ок</r> in UTF-16LE with a BOM.
    std::string bytes = "\xFF\xFE";
    const std::u16string text = u"<r>\u041e\u043a</r>";
    for (const char16_t ch : text) {
        bytes.push_back(static_cast<char>(ch & 0xFF));
        bytes.push_back(static_cast<char>(ch >> 8));
    }

    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parseUtf8(bytes, &sink);
    CHECK(parsed.has_value());
    if (parsed.has_value()) {
        CHECK_EQ(parsed->documentElement()->textContent(), std::u16string(u"Ок"));
    }
}

V8_TEST(xml_crlf_and_tabs_preserved) {
    const std::u16string source = u"<r>\r\n\t<a>1</a>\r\n</r>\r\n";
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(source, &sink);
    CHECK(parsed.has_value());
    if (parsed.has_value()) {
        CHECK_EQ(parsed->serialize(), source);
    }
}

V8_TEST(xml_processing_instruction_and_empty_elements) {
    const std::u16string source = u"<?xml version='1.0' encoding='UTF-8' standalone='yes'?>\n<r>\n  <a/>\n  <b></b>\n  <?target data?>\n</r>";
    v8::base::DiagnosticSink sink;
    auto parsed = XmlDocument::parse(source, &sink);
    CHECK(parsed.has_value());
    if (!parsed.has_value()) {
        return;
    }
    CHECK_EQ(parsed->serialize(), source);

    Node* a = parsed->documentElement()->child(u"a");
    Node* b = parsed->documentElement()->child(u"b");
    CHECK(a != nullptr && a->emptyTag());
    CHECK(b != nullptr && !b->emptyTag());
}
