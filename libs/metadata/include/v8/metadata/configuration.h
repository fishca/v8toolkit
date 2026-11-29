#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "v8/base/guid.h"

namespace v8::metadata {

enum class ObjectKind { Catalog, Document, CommonModule, Enum };

std::u16string objectKindName(ObjectKind kind);

struct Attribute {
    std::u16string name;
    std::u16string synonym;
    std::u16string typeName;
};

struct MetadataObject {
    base::Guid id;
    ObjectKind kind = ObjectKind::Catalog;
    std::u16string name;
    std::u16string synonym;
    std::vector<Attribute> attributes;
};

/// Minimal in-memory configuration model.
///
/// It is deliberately independent of any file format: the EDT XML adapter
/// (M1) fills this model, and the designer renders it.  Unknown metadata is
/// preserved by the adapter, not by this model, so a lossless round-trip does
/// not require modelling every 1C property today.
class Configuration {
public:
    std::u16string name = u"Конфигурация";
    std::u16string synonym;
    std::u16string version = u"0.1.0";
    std::vector<MetadataObject> objects;

    MetadataObject& addObject(ObjectKind kind, std::u16string objectName,
                              std::u16string objectSynonym);
    const MetadataObject* findObject(std::u16string_view objectName) const;
};

/// BSL identifiers start with a letter or underscore and contain letters,
/// digits and underscores.  Full validation happens in M1 together with the
/// reserved word list.
bool isValidIdentifier(std::u16string_view name);

/// Fixed demo configuration used by the designer until the EDT adapter lands.
Configuration demoConfiguration();

} // namespace v8::metadata
