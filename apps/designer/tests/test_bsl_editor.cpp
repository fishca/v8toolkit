#include "test_framework.h"

#include "bsl_editor.h"

#include <QCoreApplication>
#include <QTextBlock>
#include <QTextDocument>

V8_TEST(bsl_editor_hides_folded_block) {
    BslEditor editor;
    editor.setPlainText(QStringLiteral(
        "#Область Тест\n"
        "Процедура П()\n"
        "    Если Истина Тогда\n"
        "    КонецЕсли;\n"
        "КонецПроцедуры\n"
        "#КонецОбласти\n"));
    editor.refreshFolding();
    CHECK(editor.document()->findBlockByNumber(1).isVisible());

    editor.toggleFoldAtLine(0);
    QCoreApplication::processEvents();
    CHECK(editor.document()->findBlockByNumber(0).isVisible());
    CHECK(!editor.document()->findBlockByNumber(1).isVisible());
    CHECK(!editor.document()->findBlockByNumber(4).isVisible());

    editor.toggleFoldAtLine(0);
    CHECK(editor.document()->findBlockByNumber(1).isVisible());
}

V8_TEST(bsl_editor_keeps_fold_after_insert_above) {
    BslEditor editor;
    editor.setPlainText(QStringLiteral(
        "#Область Тест\n"
        "Процедура П()\n"
        "КонецПроцедуры\n"
        "#КонецОбласти\n"));
    editor.refreshFolding();
    editor.toggleFoldAtLine(0);
    CHECK(!editor.document()->findBlockByNumber(1).isVisible());

    QTextCursor cursor(editor.document());
    cursor.movePosition(QTextCursor::Start);
    cursor.insertText(QStringLiteral("// новая строка\n"));
    editor.refreshFolding();
    CHECK(editor.document()->findBlockByNumber(1).text().startsWith(QStringLiteral("#Область")));
    CHECK(!editor.document()->findBlockByNumber(2).isVisible());
}
