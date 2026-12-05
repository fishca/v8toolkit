#include "test_framework.h"

#include "bsl_folding.h"

#include <QString>

namespace {

const v8::bsl::FoldRegion* findRegion(const QVector<v8::bsl::FoldRegion>& regions,
                                      int startLine, v8::bsl::FoldKind kind) {
    for (const v8::bsl::FoldRegion& region : regions) {
        if (region.startLine == startLine && region.kind == kind) {
            return &region;
        }
    }
    return nullptr;
}

} // namespace

V8_TEST(bsl_folding_finds_nested_blocks) {
    const QString text = QStringLiteral(
        "// первый комментарий\n"
        "// второй комментарий\n"
        "#Область Тест\n"
        "Процедура П1()\n"
        "    Если Истина Тогда\n"
        "        Для Каждого Элемент Из Массив Цикл\n"
        "        КонецЦикла;\n"
        "    КонецЕсли;\n"
        "КонецПроцедуры\n"
        "#КонецОбласти\n"
        "Функция Ф1()\n"
        "    Возврат 1;\n"
        "КонецФункции\n");
    const QVector<v8::bsl::FoldRegion> regions = v8::bsl::foldRegions(text);

    const v8::bsl::FoldRegion* comment =
        findRegion(regions, 0, v8::bsl::FoldKind::Comment);
    CHECK(comment != nullptr);
    if (comment != nullptr) {
        CHECK_EQ(comment->endLine, 1);
    }
    const v8::bsl::FoldRegion* region =
        findRegion(regions, 2, v8::bsl::FoldKind::Region);
    CHECK(region != nullptr);
    if (region != nullptr) {
        CHECK_EQ(region->endLine, 9);
    }
    const v8::bsl::FoldRegion* procedure =
        findRegion(regions, 3, v8::bsl::FoldKind::Procedure);
    CHECK(procedure != nullptr);
    if (procedure != nullptr) {
        CHECK_EQ(procedure->endLine, 8);
    }
    const v8::bsl::FoldRegion* condition =
        findRegion(regions, 4, v8::bsl::FoldKind::Condition);
    CHECK(condition != nullptr);
    if (condition != nullptr) {
        CHECK_EQ(condition->endLine, 7);
    }
    const v8::bsl::FoldRegion* loop =
        findRegion(regions, 5, v8::bsl::FoldKind::Loop);
    CHECK(loop != nullptr);
    if (loop != nullptr) {
        CHECK_EQ(loop->endLine, 6);
    }
    const v8::bsl::FoldRegion* function =
        findRegion(regions, 10, v8::bsl::FoldKind::Function);
    CHECK(function != nullptr);
    if (function != nullptr) {
        CHECK_EQ(function->endLine, 12);
    }
    CHECK_EQ(regions.size(), 6);
}

V8_TEST(bsl_folding_ignores_keywords_in_strings_and_comments) {
    const QString text = QStringLiteral(
        "// Если это комментарий, он не открывает условие\n"
        "Процедура П()\n"
        "    Строка = \"КонецЕсли; Для ... Цикл\";\n"
        "    // КонецПроцедуры внутри комментария\n"
        "КонецПроцедуры\n");
    const QVector<v8::bsl::FoldRegion> regions = v8::bsl::foldRegions(text);
    const v8::bsl::FoldRegion* procedure =
        findRegion(regions, 1, v8::bsl::FoldKind::Procedure);
    CHECK(procedure != nullptr);
    if (procedure != nullptr) {
        CHECK_EQ(procedure->endLine, 4);
    }
    CHECK(findRegion(regions, 0, v8::bsl::FoldKind::Comment) == nullptr);
}
