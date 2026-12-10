#pragma once

#include <functional>

#include <QWidget>

#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"

class QComboBox;
class QToolButton;

namespace v8::mxledit {

/// Диалоги, которые открывает панель формата: сам диалог строит вкладка —
/// панели нужен документ, чтобы показать действующие цвета и числовой формат.
enum class MxlFormatDialog {
    CellFormat,
    NumberFormat,
    Fill,
};

/// Панель форматирования редактора макета: шрифт и начертание, цвет текста и
/// заливки, границы, выравнивание, перенос, поворот, числовой формат — как
/// панель табличного документа в Конфигураторе 1С.
///
/// Панель ничего не меняет сама: каждое действие отдаётся владельцу готовой
/// записью `FormatPatch` («заданы только изменённые поля»), а правку модели и
/// отмену выполняет вкладка.  Так панель остаётся представлением.
class MxlFormatBar : public QWidget {
    Q_OBJECT

public:
    using PatchHandler = std::function<void(const v8::mxl::FormatPatch&, const QString& title)>;
    using DialogHandler = std::function<void(MxlFormatDialog)>;

    explicit MxlFormatBar(QWidget* parent = nullptr);

    void setPatchHandler(PatchHandler handler);
    void setDialogHandler(DialogHandler handler);

    /// Действующий формат активной ячейки.  Пока панель обновляется, её
    /// контролы молчат: иначе смена выделения правила бы документ.  Документ
    /// нужен, чтобы показать действующие цвета: формат хранит их номера.
    void setFormat(const v8::mxl::Document& document, const v8::mxl::CellFormat& format,
                   const v8::mxl::FontSpec& font);

private:
    void build();

    /// Блокировка сигналов на время `setFormat`.
    bool updating_ = false;
    PatchHandler patchHandler_;
    DialogHandler dialogHandler_;

    QComboBox* family_ = nullptr;
    QComboBox* size_ = nullptr;
    QToolButton* bold_ = nullptr;
    QToolButton* italic_ = nullptr;
    QToolButton* underline_ = nullptr;
    QToolButton* strikeout_ = nullptr;
    QToolButton* textColor_ = nullptr;
    QToolButton* fillColor_ = nullptr;
    QComboBox* borders_ = nullptr;
    QComboBox* hAlign_ = nullptr;
    QComboBox* vAlign_ = nullptr;
    QComboBox* wrap_ = nullptr;
    QComboBox* rotate_ = nullptr;
};

} // namespace v8::mxledit
