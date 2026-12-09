#include "test_framework.h"

#include "bsl_editor.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QTextBlock>
#include <QTextDocument>
#include <QWidget>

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

V8_TEST(bsl_editor_gutter_markers_are_right_of_line_numbers) {
    BslEditor editor;
    editor.resize(420, 220);
    editor.show();
    QCoreApplication::processEvents();
    editor.setPlainText(QStringLiteral(
        "#Область Тест\n"
        "Процедура П()\n"
        "КонецПроцедуры\n"
        "#КонецОбласти\n"));
    editor.refreshFolding();
    QWidget* gutter = editor.findChild<QWidget*>(QStringLiteral("bslFoldingGutter"));
    CHECK(gutter != nullptr);
    if (gutter == nullptr) {
        return;
    }
    // Номера строк — в левой части полосы, маркеры — правее, у линии: клик по
    // маркеру сворачивает блок, клик по номеру не делает ничего (ADR-0099).
    const int rowY = QFontMetrics(editor.font()).height() / 2;
    QMouseEvent numberClick(QEvent::MouseButtonPress, QPointF(4, rowY), QPointF(4, rowY),
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(gutter, &numberClick);
    CHECK(editor.document()->findBlockByNumber(1).isVisible());

    const int markerX = gutter->width() - 3;
    QMouseEvent markerClick(QEvent::MouseButtonPress, QPointF(markerX, rowY),
                            QPointF(markerX, rowY), Qt::LeftButton, Qt::LeftButton,
                            Qt::NoModifier);
    QApplication::sendEvent(gutter, &markerClick);
    CHECK(!editor.document()->findBlockByNumber(1).isVisible());

    QApplication::sendEvent(gutter, &numberClick);
    CHECK(!editor.document()->findBlockByNumber(1).isVisible());
}
