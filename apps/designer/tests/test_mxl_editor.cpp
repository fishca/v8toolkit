#include "test_framework.h"

#include "mxledit/mxl_canvas.h"
#include "mxledit/mxl_editor.h"
#include "mxledit/mxl_layout.h"
#include "v8/mxl/mxl_validate.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QTemporaryDir>

#include <string>

namespace {

using v8::mxledit::cellName;
using v8::mxledit::columnName;
using v8::mxledit::MxlEditCanvas;
using v8::mxledit::MxlEditor;
using v8::mxledit::MxlLayout;
using v8::mxledit::parseCellName;

void sendKey(QWidget* widget, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(widget, &event);
}

/// Показывает редактор: холсту нужна геометрия, иначе клики и клавиши не
/// попадают в ячейки.
void showEditor(MxlEditor& editor) {
    editor.resize(1000, 700);
    editor.show();
    QApplication::processEvents();
}

QString cellText(const MxlEditor& editor, int row, int column) {
    const v8::mxl::Document& document = editor.editDocument();
    const v8::mxl::Cell* cell = document.cellAt(row, column);
    return cell != nullptr ? QString::fromStdU16String(cell->text) : QString();
}

QPlainTextEdit* cellEditorOf(MxlEditCanvas* canvas) {
    return canvas->findChild<QPlainTextEdit*>(QStringLiteral("mxlCellEditor"));
}

} // namespace

V8_TEST(mxl_names_round_trip) {
    CHECK_EQ(columnName(0), QStringLiteral("A"));
    CHECK_EQ(columnName(25), QStringLiteral("Z"));
    CHECK_EQ(columnName(26), QStringLiteral("AA"));
    CHECK_EQ(cellName(0, 0), QStringLiteral("A1"));
    CHECK_EQ(cellName(9, 27), QStringLiteral("AB10"));

    int row = -1;
    int column = -1;
    int right = -1;
    int bottom = -1;
    CHECK(parseCellName(QStringLiteral("B3"), &row, &column, &right, &bottom));
    CHECK_EQ(row, 2);
    CHECK_EQ(column, 1);
    CHECK_EQ(right, 1);
    CHECK_EQ(bottom, 2);

    CHECK(parseCellName(QStringLiteral("C2:A1"), &row, &column, &right, &bottom));
    CHECK_EQ(row, 0);
    CHECK_EQ(column, 0);
    CHECK_EQ(right, 2);
    CHECK_EQ(bottom, 1);

    CHECK(!parseCellName(QStringLiteral("1A"), &row, &column, &right, &bottom));
    CHECK(!parseCellName(QString(), &row, &column, &right, &bottom));
}

V8_TEST(mxl_layout_geometry_matches_document) {
    v8::mxl::EditSession session;
    std::u16string error;
    CHECK(v8::mxl::EditSession::createEmpty(3, 4, &session, &error));
    CHECK(session.setText({0, 0}, u"Текст", &error));
    CHECK(session.setRowHeight(1, 288, &error)); // 1 дюйм = 96 px
    CHECK(session.setColumnWidth(2, 80, &error));

    MxlLayout layout;
    layout.setDocument(&session.document());
    CHECK(layout.valid());
    CHECK_EQ(layout.documentRowCount(), 3);
    CHECK_EQ(layout.documentColumnCount(), 4);

    // Поле листа: первая ячейка начинается с `kMargin`, ширина колонки — в
    // восьмых «стандартного символа».
    const QRectF first = layout.cellRect(0, 0);
    CHECK_EQ(first.x(), v8::mxledit::kMargin);
    CHECK(first.width() > 0.0);
    CHECK_EQ(layout.rowTop(0), v8::mxledit::kMargin);
    CHECK(layout.rowHeight(1) > layout.rowHeight(0));
    CHECK(layout.columnWidth(2) > layout.columnWidth(0));

    // Точка в центре ячейки возвращает ту же ячейку.
    int row = -1;
    int column = -1;
    CHECK(layout.hitTest(first.center(), &row, &column));
    CHECK_EQ(row, 0);
    CHECK_EQ(column, 0);

    // Раскладка добивает сетку дальше содержимого: редактор показывает лист
    // больше последней ячейки.
    layout.ensureSize(40, 20);
    CHECK_EQ(layout.rowCount(), 40);
    CHECK_EQ(layout.columnCount(), 20);
    CHECK(layout.cellRect(39, 19).isValid());
}

V8_TEST(mxl_editor_typing_and_undo) {
    MxlEditor editor;
    showEditor(editor);
    editor.newDocument(4, 3);
    MxlEditCanvas* canvas = editor.canvas();
    CHECK(canvas != nullptr);
    CHECK(editor.hasDocument());

    canvas->setFocus();
    canvas->selectCell(0, 0);
    sendKey(canvas, Qt::Key_F2);
    QPlainTextEdit* cellEditor = cellEditorOf(canvas);
    CHECK(cellEditor != nullptr);
    if (cellEditor == nullptr) {
        return;
    }
    cellEditor->setPlainText(QStringLiteral("Привет"));
    sendKey(cellEditor, Qt::Key_Return);
    QApplication::processEvents();

    CHECK_EQ(cellText(editor, 0, 0), QStringLiteral("Привет"));
    CHECK(editor.isDirty());
    // Enter принимает ввод и уводит вниз, как в 1С.
    CHECK_EQ(canvas->activeRow(), 1);
    CHECK_EQ(canvas->activeColumn(), 0);

    editor.undo();
    QApplication::processEvents();
    CHECK(cellText(editor, 0, 0).isEmpty());
    CHECK(!editor.isDirty());
    editor.redo();
    QApplication::processEvents();
    CHECK_EQ(cellText(editor, 0, 0), QStringLiteral("Привет"));
}

V8_TEST(mxl_editor_format_patch_and_undo) {
    MxlEditor editor;
    showEditor(editor);
    editor.newDocument(2, 2);
    MxlEditCanvas* canvas = editor.canvas();
    canvas->selectRange(0, 0, 1, 1);

    v8::mxl::FormatPatch patch;
    patch.bold = true;
    patch.fillColor = 0x0000FFu; // COLORREF: R | G<<8 | B<<16 → красный
    canvas->applyFormat(patch, QStringLiteral("Полужирный"));
    QApplication::processEvents();

    const v8::mxl::Document& document = editor.editDocument();
    const v8::mxl::Cell* cell = document.cellAt(0, 0);
    CHECK(cell != nullptr);
    if (cell == nullptr) {
        return;
    }
    const v8::mxl::CellFormat* format = document.formatAt(cell->format);
    CHECK(format != nullptr);
    if (format == nullptr) {
        return;
    }
    CHECK(format->bgColor >= 0);
    CHECK(format->font >= 0);
    if (format->font >= 0) {
        CHECK(document.fonts[static_cast<std::size_t>(format->font)].bold);
    }

    editor.undo();
    QApplication::processEvents();
    // До правки у ячейки не было ни формата, ни записи: отмена возвращает
    // пустую строку, а не «ячейку с форматом по умолчанию».
    const v8::mxl::Cell* restored = editor.editDocument().cellAt(0, 0);
    CHECK(restored == nullptr || restored->format == 0);
    if (restored != nullptr) {
        const v8::mxl::CellFormat* restoredFormat =
            editor.editDocument().formatAt(restored->format);
        CHECK(restoredFormat == nullptr || restoredFormat->bgColor < 0);
    }
}

V8_TEST(mxl_editor_insert_rows_shifts_content_and_merges) {
    MxlEditor editor;
    showEditor(editor);
    editor.newDocument(3, 2);
    MxlEditCanvas* canvas = editor.canvas();
    std::u16string unused;
    Q_UNUSED(unused);

    canvas->selectCell(2, 0);
    sendKey(canvas, Qt::Key_F2);
    QPlainTextEdit* cellEditor = cellEditorOf(canvas);
    CHECK(cellEditor != nullptr);
    if (cellEditor == nullptr) {
        return;
    }
    cellEditor->setPlainText(QStringLiteral("Низ"));
    sendKey(cellEditor, Qt::Key_Return);
    QApplication::processEvents();
    CHECK_EQ(cellText(editor, 2, 0), QStringLiteral("Низ"));

    canvas->selectRange(0, 1, 1, 1);
    canvas->insertRows(true);
    QApplication::processEvents();
    // Строка с текстом уехала вниз, новая строка пуста.
    CHECK(cellText(editor, 2, 0).isEmpty());
    CHECK_EQ(cellText(editor, 3, 0), QStringLiteral("Низ"));

    editor.undo();
    QApplication::processEvents();
    CHECK_EQ(cellText(editor, 2, 0), QStringLiteral("Низ"));
    CHECK(cellText(editor, 3, 0).isEmpty());
}

V8_TEST(mxl_editor_merge_and_unmerge) {
    MxlEditor editor;
    showEditor(editor);
    editor.newDocument(2, 3);
    MxlEditCanvas* canvas = editor.canvas();
    canvas->selectRange(0, 0, 2, 0);
    canvas->mergeCells();
    QApplication::processEvents();
    CHECK_EQ(editor.editDocument().merges.size(), static_cast<std::size_t>(1));

    canvas->selectCell(0, 0);
    canvas->unmergeCells();
    QApplication::processEvents();
    CHECK(editor.editDocument().merges.empty());

    editor.undo();
    QApplication::processEvents();
    CHECK_EQ(editor.editDocument().merges.size(), static_cast<std::size_t>(1));
}

V8_TEST(mxl_editor_save_and_load_round_trip) {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("макет.mxl"));

    {
        MxlEditor editor;
        showEditor(editor);
        editor.newDocument(2, 2);
        MxlEditCanvas* canvas = editor.canvas();
        canvas->selectCell(1, 0);
        sendKey(canvas, Qt::Key_F2);
        QPlainTextEdit* cellEditor = cellEditorOf(canvas);
        if (cellEditor == nullptr) {
            CHECK(cellEditor != nullptr);
            return;
        }
        cellEditor->setPlainText(QStringLiteral("Сумма [Итого]"));
        sendKey(cellEditor, Qt::Key_Escape);
        QApplication::processEvents();
        // Esc отменяет ввод — значение задаём через панель заполнения.
        canvas->selectCell(1, 0);
        canvas->setFill(v8::mxl::CellFill::Template, QStringLiteral("Сумма [Итого]"), QString());
        QApplication::processEvents();

        QString error;
        CHECK(editor.saveAs(path, &error));
        CHECK(error.isEmpty());
        CHECK(!editor.isDirty());
        CHECK(QFile::exists(path));
    }

    MxlEditor loaded;
    showEditor(loaded);
    QString error;
    CHECK(loaded.loadFile(path, &error));
    CHECK(error.isEmpty());
    CHECK_EQ(cellText(loaded, 1, 0), QStringLiteral("Сумма [Итого]"));
    const v8::mxl::Cell* cell = loaded.editDocument().cellAt(1, 0);
    CHECK(cell != nullptr);
    if (cell != nullptr) {
        CHECK(cell->fill == v8::mxl::CellFill::Template);
    }
}

V8_TEST(mxl_editor_paste_from_clipboard) {
    MxlEditor editor;
    showEditor(editor);
    editor.newDocument(3, 3);
    MxlEditCanvas* canvas = editor.canvas();

    // Буфер обмена — обычный текст с табуляцией и переводом строки: так 1С и
    // другие программы отдают таблицу.
    QApplication::clipboard()->setText(QStringLiteral("А\tБ\nВ\tГ"));
    canvas->selectCell(0, 0);
    canvas->paste();
    QApplication::processEvents();
    CHECK_EQ(cellText(editor, 0, 0), QStringLiteral("А"));
    CHECK_EQ(cellText(editor, 0, 1), QStringLiteral("Б"));
    CHECK_EQ(cellText(editor, 1, 0), QStringLiteral("В"));
    CHECK_EQ(cellText(editor, 1, 1), QStringLiteral("Г"));

    editor.undo();
    QApplication::processEvents();
    CHECK(cellText(editor, 0, 0).isEmpty());
}

V8_TEST(mxl_editor_scenario_print_form_from_scratch) {
    // Сценарий §1.1 плана целиком, но через те же операции, что у мыши и
    // панели: новый макет → шапка → параметр и шаблон → формат числа →
    // объединение → область → печать → файл → повторное открытие.
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("счёт.mxl"));
    {
        MxlEditor editor;
        showEditor(editor);
        editor.newDocument(4, 3);
        MxlEditCanvas* canvas = editor.canvas();

        canvas->selectCell(0, 0);
        canvas->setFill(v8::mxl::CellFill::Text, QStringLiteral("Счёт на оплату"), QString());
        canvas->selectRange(0, 0, 2, 0);
        canvas->mergeCells();
        v8::mxl::FormatPatch header;
        header.bold = true;
        header.fontSizeSet = true;
        header.fontSizeTenthPt = 120;
        header.horizontalAlign = 6;
        canvas->applyFormat(header, QStringLiteral("Шапка"));

        canvas->selectCell(0, 1);
        canvas->setFill(v8::mxl::CellFill::Parameter, QStringLiteral("Дата"), QString());
        canvas->selectCell(1, 0);
        canvas->setFill(v8::mxl::CellFill::Template, QStringLiteral("Итого: [Сумма]"),
                        QString());
        canvas->selectCell(1, 1);
        v8::mxl::FormatPatch number;
        number.numberSet = true;
        number.numberPattern = u"ЧЦ=15; ЧДЦ=2";
        number.numberLanguage = u"ru";
        canvas->applyFormat(number, QStringLiteral("Числовой формат"));

        QString error;
        const bool areaAdded = editor.runEdit(
            QStringLiteral("Область"), 0, -1,
            [](v8::mxl::EditSession& session, std::u16string* message) {
                v8::mxl::NamedArea area;
                area.name = u"Шапка";
                area.top = 0;
                area.bottom = 1;
                return session.addArea(area, message);
            },
            &error);
        CHECK(areaAdded);
        const bool printed = editor.runEdit(
            QStringLiteral("Печать"), 0, -1,
            [](v8::mxl::EditSession& session, std::u16string* message) {
                v8::mxl::PrintSettings settings;
                settings.pageSize = u"A4";
                settings.orientation = 2;
                settings.scale = 90;
                return session.setPrintSettings(settings, message);
            },
            &error);
        CHECK(printed);

        CHECK(editor.saveAs(path, &error));
        CHECK(error.isEmpty());
    }

    MxlEditor loaded;
    showEditor(loaded);
    QString error;
    CHECK(loaded.loadFile(path, &error));
    const v8::mxl::Document& document = loaded.editDocument();
    CHECK_EQ(document.merges.size(), static_cast<std::size_t>(1));
    CHECK_EQ(document.namedAreas.size(), static_cast<std::size_t>(1));
    CHECK_EQ(document.namedAreas.front().name, u"Шапка");
    CHECK_EQ(document.printSettings.pageSize, u"A4");
    CHECK_EQ(document.printSettings.orientation, 2);
    CHECK_EQ(document.printSettings.scale, 90);
    const v8::mxl::Cell* parameter = document.cellAt(0, 1);
    CHECK(parameter != nullptr);
    if (parameter != nullptr) {
        CHECK(parameter->fill == v8::mxl::CellFill::Parameter);
        CHECK_EQ(parameter->text, u"Дата");
    }
    const v8::mxl::Cell* amount = document.cellAt(1, 1);
    CHECK(amount != nullptr);
    if (amount != nullptr) {
        const v8::mxl::CellFormat* format = document.formatAt(amount->format);
        CHECK(format != nullptr);
        if (format != nullptr && format->numberFormat >= 0) {
            const v8::mxl::DataFormat* dataFormat = document.dataFormatAt(format->numberFormat);
            CHECK(dataFormat != nullptr);
            if (dataFormat != nullptr) {
                CHECK_EQ(dataFormat->pattern, u"ЧЦ=15; ЧДЦ=2");
            }
        } else {
            CHECK(false);
        }
    }
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(document)));
}

V8_TEST(mxl_editor_dump_has_cells) {
    MxlEditor editor;
    showEditor(editor);
    editor.newDocument(2, 2);
    MxlEditCanvas* canvas = editor.canvas();
    canvas->selectCell(0, 0);
    sendKey(canvas, Qt::Key_F2);
    QPlainTextEdit* cellEditor = cellEditorOf(canvas);
    if (cellEditor == nullptr) {
        CHECK(cellEditor != nullptr);
        return;
    }
    cellEditor->setPlainText(QStringLiteral("A"));
    sendKey(cellEditor, Qt::Key_Return);
    QApplication::processEvents();

    const QString dump = editor.dump();
    CHECK(dump.contains(QStringLiteral("cell\tA1\t")));
    CHECK(dump.contains(QStringLiteral("text\tA1\t0\tA")));
    CHECK(dump.contains(QStringLiteral("layout\t")));
}
