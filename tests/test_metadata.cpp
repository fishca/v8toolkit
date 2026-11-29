#include "test_framework.h"
#include "v8/metadata/configuration.h"

V8_TEST(metadata_demo_configuration) {
    const v8::metadata::Configuration configuration = v8::metadata::demoConfiguration();
    CHECK_EQ(configuration.objects.size(), static_cast<std::size_t>(5));
    CHECK(configuration.findObject(u"Товары") != nullptr);
    CHECK(configuration.findObject(u"товары") != nullptr);
    CHECK(configuration.findObject(u"НетТакого") == nullptr);
}

V8_TEST(metadata_identifier_validation) {
    CHECK(v8::metadata::isValidIdentifier(u"Товары"));
    CHECK(v8::metadata::isValidIdentifier(u"_Служебный"));
    CHECK(v8::metadata::isValidIdentifier(u"Товары2"));
    CHECK(!v8::metadata::isValidIdentifier(u""));
    CHECK(!v8::metadata::isValidIdentifier(u"2Товары"));
    CHECK(!v8::metadata::isValidIdentifier(u"Товары-Услуги"));
}
