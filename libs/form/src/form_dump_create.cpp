#include "v8/form/form_dump_create.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/xml/document.h"
#include "v8/xml/node.h"

namespace v8::form {
namespace {

std::optional<std::string> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return std::nullopt;
    }
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

bool writeFile(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        return false;
    }
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(output);
}

std::string escapeXml(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
        case '&':
            result += "&amp;";
            break;
        case '<':
            result += "&lt;";
            break;
        case '>':
            result += "&gt;";
            break;
        case '"':
            result += "&quot;";
            break;
        case '\'':
            result += "&apos;";
            break;
        default:
            result += ch;
            break;
        }
    }
    return result;
}

std::string lowerAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return text;
}

bool writeDocument(const std::filesystem::path& path,
                   const v8::xml::XmlDocument& document) {
    // serializeUtf8 уже добавляет BOM для документа, прочитанного с BOM;
    // повторное добавление давало два BOM и платформа считала файл пустым.
    return writeFile(path, document.serializeUtf8());
}

std::string formMetadataTemplate(std::string_view uuid,
                                 std::string_view name,
                                 std::string_view synonym) {
    std::string content = escapeXml(name);
    std::string synonymXml;
    if (!synonym.empty()) {
        synonymXml = "<Synonym><v8:item><v8:lang>ru</v8:lang><v8:content>" +
                     escapeXml(synonym) + "</v8:content></v8:item></Synonym>";
    } else {
        synonymXml = "<Synonym/>";
    }
    std::ostringstream out;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<MetaDataObject xmlns=\"http://v8.1c.ru/8.3/MDClasses\" "
           "xmlns:app=\"http://v8.1c.ru/8.2/managed-application/core\" "
           "xmlns:cfg=\"http://v8.1c.ru/8.1/data/enterprise/current-config\" "
           "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\" "
           "xmlns:v8ui=\"http://v8.1c.ru/8.1/data/ui\" "
           "xmlns:xr=\"http://v8.1c.ru/8.3/xcf/readable\" "
           "xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" "
           "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
           "version=\"2.20\">\n"
           "\t<Form uuid=\""
        << uuid << "\">\n"
                    "\t\t<Properties>\n"
                    "\t\t\t<Name>"
        << content
        << "</Name>\n"
           "\t\t\t"
        << synonymXml
        << "\n"
           "\t\t\t<Comment/>\n"
           "\t\t\t<FormType>Managed</FormType>\n"
           "\t\t\t<IncludeHelpInContents>false</IncludeHelpInContents>\n"
           "\t\t\t<UsePurposes>\n"
           "\t\t\t\t<v8:Value xsi:type=\"app:ApplicationUsePurpose\">"
           "PlatformApplication</v8:Value>\n"
           "\t\t\t\t<v8:Value xsi:type=\"app:ApplicationUsePurpose\">"
           "MobilePlatformApplication</v8:Value>\n"
           "\t\t\t</UsePurposes>\n"
           "\t\t</Properties>\n"
           "\t</Form>\n"
           "</MetaDataObject>\n";
    return out.str();
}

/// Пустая управляемая форма: командная панель, группа «Основная» и реквизит
/// «Объект».  У справочника форма бывает формой элемента и папки
/// (`UseForFoldersAndItems`), у документа такого деления нет; тип реквизита
/// «Объект» тоже зависит от вида владельца.
std::string emptyFormTemplate(FormOwnerKind owner, std::string_view objectName) {
    std::ostringstream out;
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
           "xmlns:cfg=\"http://v8.1c.ru/8.1/data/enterprise/current-config\" "
           "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\" version=\"2.20\">\n";
    if (owner == FormOwnerKind::Catalog) {
        out << "\t<UseForFoldersAndItems>Items</UseForFoldersAndItems>\n";
    }
    out << "\t<AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\"/>\n"
           "\t<ChildItems>\n"
           "\t\t<UsualGroup name=\"Основная\" id=\"1\">\n"
           "\t\t\t<Group>Vertical</Group>\n"
           "\t\t\t<ChildItems/>\n"
           "\t\t</UsualGroup>\n"
           "\t</ChildItems>\n"
           "\t<Attributes>\n"
           "\t\t<Attribute name=\"Объект\" id=\"1\">\n"
           "\t\t\t<Type><v8:Type>cfg:"
        << (owner == FormOwnerKind::Catalog ? "CatalogObject." : "DocumentObject.")
        << escapeXml(objectName)
        << "</v8:Type></Type>\n"
           "\t\t\t<MainAttribute>true</MainAttribute>\n"
           "\t\t\t<SavedData>true</SavedData>\n"
           "\t\t</Attribute>\n"
           "\t</Attributes>\n"
           "</Form>\n";
    return out.str();
}

const char* collectionDirectory(FormOwnerKind owner) {
    return owner == FormOwnerKind::Catalog ? "Catalogs" : "Documents";
}

const char16_t* objectElementName(FormOwnerKind owner) {
    return owner == FormOwnerKind::Catalog ? u"Catalog" : u"Document";
}

} // namespace

bool createFormInDump(const std::filesystem::path& dumpRoot,
                      std::u16string_view catalogName,
                      std::u16string_view formName,
                      std::u16string_view synonym,
                      FormDumpCreateResult* result) {
    return createFormInDump(dumpRoot, FormOwnerKind::Catalog, catalogName, formName, synonym,
                            result);
}

bool createFormInDump(const std::filesystem::path& dumpRoot, FormOwnerKind owner,
                      std::u16string_view objectName,
                      std::u16string_view formName,
                      std::u16string_view synonym,
                      FormDumpCreateResult* result) {
    FormDumpCreateResult local;
    FormDumpCreateResult* out = result != nullptr ? result : &local;
    *out = FormDumpCreateResult();

    if (objectName.empty() || formName.empty()) {
        out->error = "не заданы объект или имя формы";
        return false;
    }

    const std::string objectUtf8 = v8::base::toUtf8(objectName);
    const std::string formUtf8 = v8::base::toUtf8(formName);
    const std::string synonymUtf8 = v8::base::toUtf8(synonym);
    const std::string collection = collectionDirectory(owner);
    const std::filesystem::path objectFile = dumpRoot / collection / (objectUtf8 + ".xml");
    const auto bytes = readFile(objectFile);
    if (!bytes.has_value()) {
        out->error = "не найден " + objectFile.string();
        return false;
    }

    v8::base::DiagnosticSink diagnostics;
    auto document = v8::xml::XmlDocument::parseUtf8(*bytes, &diagnostics);
    if (!document.has_value()) {
        out->error = "не разобран XML объекта";
        return false;
    }
    v8::xml::Node* root = document->documentElement();
    if (root == nullptr) {
        out->error = "в XML объекта нет корня";
        return false;
    }
    // В выгрузке ChildObjects лежит внутри Catalog/Document, а не в корне
    // MetaDataObject; ошибка давала второй ChildObjects в конце документа.
    v8::xml::Node* object = root->childLocal(objectElementName(owner));
    if (object == nullptr) {
        object = root;
    }
    v8::xml::Node* childObjects = object->childLocal(u"ChildObjects");
    if (childObjects == nullptr) {
        childObjects = &object->appendElement(u"ChildObjects");
    }
    for (const auto& child : childObjects->children()) {
        if (child->isElement() && child->localName() == u"Form" &&
            child->textContent() == formName) {
            out->error = "форма с таким именем уже есть";
            return false;
        }
    }
    childObjects->appendElement(u"Form").appendText(std::u16string(formName));

    const std::filesystem::path formsDir = dumpRoot / collection / objectUtf8 / "Forms";
    const std::filesystem::path formMetaFile = formsDir / (formUtf8 + ".xml");
    const std::filesystem::path formDir = formsDir / formUtf8 / "Ext";
    if (std::filesystem::exists(formMetaFile) || std::filesystem::exists(formDir)) {
        out->error = "файлы формы уже существуют";
        return false;
    }

    const std::string uuid = lowerAscii(v8::base::Guid::generate().toAsciiString());
    if (!writeDocument(objectFile, *document)) {
        out->error = "не удалось записать XML объекта";
        return false;
    }
    if (!std::filesystem::create_directories(formDir)) {
        out->error = "не удалось создать каталог формы";
        return false;
    }
    if (!writeFile(formMetaFile,
                   formMetadataTemplate(uuid, formUtf8, synonymUtf8))) {
        out->error = "не удалось записать дескриптор формы";
        return false;
    }
    const std::filesystem::path formFile = formDir / "Form.xml";
    if (!writeFile(formFile, emptyFormTemplate(owner, objectUtf8))) {
        out->error = "не удалось записать Form.xml";
        return false;
    }

    out->ok = true;
    out->formXmlPath = v8::base::toUtf8(formFile.u16string());
    return true;
}

} // namespace v8::form
