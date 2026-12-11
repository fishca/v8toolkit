#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <QString>
#include <QWidget>

#include "mxledit/mxl_canvas.h"
#include "mxledit/mxl_format_bar.h"
#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"

class QCheckBox;
class QLabel;
class QListWidget;
class QToolButton;
class QUndoStack;
class QPixmap;

namespace v8::mxledit {

class MxlEditCommand;

/// Вкладка редактора макета.  Документ и правка — `v8::mxl::EditSession` из
/// `libs/mxl`; холст, панель формата и панель областей — только представления,
/// поэтому каждая операция идёт через `runEdit` и попадает в undo-стек одной
/// командой (§5.3, §5.9 плана).
class MxlEditor : public QWidget, public MxlEditHost {
    Q_OBJECT

public:
    explicit MxlEditor(QWidget* parent = nullptr);
    /// Гасит undo-стек до разрушения: при уничтожении `QUndoStack` сообщает
    /// `canUndoChanged`/`cleanChanged`, а `this` к этому моменту уже наполовину
    /// разрушен (та же причина, что у `FormDesigner`).
    ~MxlEditor() override;

    /// Открыть файл `.mxl` с диска.
    bool loadFile(const QString& path, QString* error = nullptr);
    /// Открыть тело макета из базы: `elementName` — элемент для подписи.
    bool loadBytes(std::span<const std::uint8_t> bytes, const QString& elementName,
                   QString* error = nullptr);
    /// Новый пустой макет: строки и колонки, как у «Вставить макет 1×1».
    void newDocument(int rows, int columns);
    bool save(QString* error = nullptr);
    bool saveAs(const QString& path, QString* error = nullptr);
    /// Байты текущего документа: то, что уйдёт в файл или в тело базы.
    bool toBytes(std::vector<std::uint8_t>* bytes, QString* error = nullptr);
    /// Тело записано (в файл или в базу): документ становится чистым.
    void markSavedBytes(std::vector<std::uint8_t> bytes);
    /// Подпись вкладки — имя макета из базы или имя файла.
    void setTitle(const QString& title);
    /// Сохранение в базу (P6): обработчик ставит оболочка; без него вкладка
    /// сохраняет только в файл.
    void setSaveHandler(std::function<bool(QString* error)> handler);

    QString filePath() const {
        return filePath_;
    }
    QString elementName() const {
        return elementName_;
    }
    QString displayTitle() const;
    bool isDirty() const;
    bool canUndo() const;
    bool canRedo() const;
    bool hasDocument() const;

    void undo();
    void redo();
    void focusCanvas();
    /// Переход к адресу «A1» / «A1:C3» (поле «Перейти», `--mxl-cell`).
    bool goTo(const QString& address);
    MxlEditCanvas* canvas() const {
        return canvas_;
    }
    const v8::mxl::EditSession* session() const {
        return session_.get();
    }
    /// Таблица раскладки и содержимого для `--mxl-dump` и тестов.
    QString dump() const;
    /// Снимок диалога предпросмотра печати для `--mxl-print-preview-screenshot`:
    /// диалог раскладывает страницы, показывается и снимается без участия
    /// человека.  Пустой снимок — документ не открыт.
    QPixmap grabPrintPreview(QString* error = nullptr);

    // MxlEditHost
    const v8::mxl::Document& editDocument() const override;
    bool runEdit(const QString& title, int firstRow, int lastRow, const EditBody& body,
                 QString* error) override;
    void editStatus(const QString& text) override;
    void editApplied() override;
    void undoRequested() override;
    void redoRequested() override;
    void goToRequested() override;

signals:
    void titleChanged();
    void dirtyChanged(bool dirty);
    void statusMessage(const QString& text);
    void canUndoChanged(bool canUndo);
    void canRedoChanged(bool canRedo);

private:
    friend class MxlEditCommand;

    void buildUi();
    void updateTitle();
    void updateActions();
    void updateFormatBar();
    void updateStatus();
    void updateAreaList();
    void restoreSnapshot(const v8::mxl::DocumentSnapshot& snapshot, const QString& title);
    void openDialog(MxlFormatDialog dialog);
    void openNumberDialog();
    void openFillDialog();
    void openPrintDialog();
    void openRowHeightDialog();
    void openColumnWidthDialog();
    /// «Рисунок»: прямоугольник, надпись или линия по выделению.
    void openDrawingDialog();
    /// «Картинка»: файл изображения встраивается в макет по выделению.
    void openPictureDialog();
    /// «Просмотр»: предпросмотр печати с разрывами страниц и параметрами печати.
    void openPreviewDialog();
    void addAreaFromSelection();
    void editAreaFromList();
    void removeAreaFromList();
    void selectAreaFromList();
    /// Действующий формат и шрифт активной ячейки.
    void activeFormatAndFont(v8::mxl::CellFormat* format, v8::mxl::FontSpec* font) const;
    QString suggestedPath() const;

    std::unique_ptr<v8::mxl::EditSession> session_;
    QUndoStack* undo_ = nullptr;
    MxlFormatBar* formatBar_ = nullptr;
    MxlEditCanvas* canvas_ = nullptr;
    QListWidget* areaList_ = nullptr;
    QCheckBox* showAreas_ = nullptr;
    QLabel* positionLabel_ = nullptr;
    QLabel* hintLabel_ = nullptr;
    QLabel* zoomLabel_ = nullptr;
    QToolButton* undoButton_ = nullptr;
    QToolButton* redoButton_ = nullptr;
    QString filePath_;
    QString elementName_;
    QString title_;
    std::function<bool(QString* error)> saveHandler_;
    bool updating_ = false;
};

} // namespace v8::mxledit
