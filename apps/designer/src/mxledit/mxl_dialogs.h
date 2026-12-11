#pragma once

#include <QDialog>
#include <QString>

#include <string>

#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QSpinBox;

namespace v8::mxledit {

/// «Формат ячейки» — полный набор свойств оформления в одном диалоге, как в
/// Конфигураторе 1С.  Диалог задаёт формат целиком: все поля инициализированы
/// текущим форматом, и возвращённая запись применяется к выделению.
class MxlCellFormatDialog : public QDialog {
    Q_OBJECT

public:
    /// `document` — для цветов, линий и форматов данных: формат хранит номера,
    /// а не значения.  `font` — действующий шрифт ячейки: он живёт отдельной
    /// таблицей и в `CellFormat` есть только его номер.
    MxlCellFormatDialog(const v8::mxl::Document& document, const v8::mxl::CellFormat& format,
                        const v8::mxl::FontSpec& font, QWidget* parent = nullptr);

    /// Изменение формата по состоянию полей диалога.
    v8::mxl::FormatPatch patch() const;

private:
    QComboBox* family_ = nullptr;
    QComboBox* size_ = nullptr;
    QCheckBox* bold_ = nullptr;
    QCheckBox* italic_ = nullptr;
    QCheckBox* underline_ = nullptr;
    QCheckBox* strikeout_ = nullptr;
    QComboBox* textColor_ = nullptr;
    QComboBox* fillColor_ = nullptr;
    QComboBox* pattern_ = nullptr;
    QComboBox* patternColor_ = nullptr;
    QComboBox* hAlign_ = nullptr;
    QComboBox* vAlign_ = nullptr;
    QComboBox* wrap_ = nullptr;
    QSpinBox* rotate_ = nullptr;
    QComboBox* borderPreset_ = nullptr;
    QComboBox* borderStyle_ = nullptr;
    QSpinBox* borderThickness_ = nullptr;
    QComboBox* borderColor_ = nullptr;
    QComboBox* numberPreset_ = nullptr;
    QLineEdit* numberPattern_ = nullptr;
    QCheckBox* markNegatives_ = nullptr;
};

/// «Числовой формат»: пресеты 1С (число, дата, процент) плюс своя строка.
/// Произвольную строку редактор молча не пишет — список пресетов есть (§5.7).
class MxlNumberFormatDialog : public QDialog {
    Q_OBJECT

public:
    MxlNumberFormatDialog(const std::u16string& pattern, bool markNegatives,
                          QWidget* parent = nullptr);

    /// «Нет формата»: снять числовой формат у ячейки.
    bool isNone() const;
    std::u16string pattern() const;
    bool markNegatives() const;

private:
    QComboBox* preset_ = nullptr;
    QLineEdit* pattern_ = nullptr;
    QCheckBox* markNegatives_ = nullptr;
};

/// «Параметры печати»: страница, ориентация, масштаб, поля и колонтитулы.
class MxlPrintDialog : public QDialog {
    Q_OBJECT

public:
    explicit MxlPrintDialog(const v8::mxl::PrintSettings& settings,
                            QWidget* parent = nullptr);

    v8::mxl::PrintSettings settings() const;

private:
    QComboBox* pageSize_ = nullptr;
    QComboBox* orientation_ = nullptr;
    QSpinBox* scale_ = nullptr;
    QSpinBox* top_ = nullptr;
    QSpinBox* bottom_ = nullptr;
    QSpinBox* left_ = nullptr;
    QSpinBox* right_ = nullptr;
    QSpinBox* header_ = nullptr;
    QSpinBox* footer_ = nullptr;
};

/// «Свойства области»: имя и границы (строки, колонки или прямоугольник).
class MxlAreaDialog : public QDialog {
    Q_OBJECT

public:
    MxlAreaDialog(const QString& name, int top, int left, int bottom, int right,
                  QWidget* parent = nullptr);

    QString areaName() const;
    /// Область задана строками, колонками или прямоугольником.
    v8::mxl::NamedArea::Type type() const;
    int top() const;
    int left() const;
    int bottom() const;
    int right() const;

private:
    QLineEdit* name_ = nullptr;
    QComboBox* type_ = nullptr;
    QSpinBox* top_ = nullptr;
    QSpinBox* left_ = nullptr;
    QSpinBox* bottom_ = nullptr;
    QSpinBox* right_ = nullptr;
};

/// «Рисунок»: вид графического объекта, границы и текст надписи.  Границы
/// вводятся в клетках 1-based, как в Конфигураторе; конец не раньше начала.
class MxlDrawingDialog : public QDialog {
    Q_OBJECT

public:
    /// `top`/`left`/`bottom`/`right` — границы выделения в модели (0-based):
    /// они же значения по умолчанию.
    MxlDrawingDialog(int top, int left, int bottom, int right, QWidget* parent = nullptr);

    v8::mxl::DrawingKind kind() const;
    int top() const;
    int left() const;
    int bottom() const;
    int right() const;
    QString text() const;
    bool autoSize() const;

private:
    QComboBox* kind_ = nullptr;
    QSpinBox* top_ = nullptr;
    QSpinBox* left_ = nullptr;
    QSpinBox* bottom_ = nullptr;
    QSpinBox* right_ = nullptr;
    QPlainTextEdit* text_ = nullptr;
    QCheckBox* autoSize_ = nullptr;
};
/// «Картинка»: файл изображения (PNG/JPEG/SVG) и способ вписывания в рамку
/// рисунка.  Байты картинки встраиваются в макет — так же хранит их платформа,
/// а не ссылкой на файл.
class MxlPictureDialog : public QDialog {
    Q_OBJECT

public:
    explicit MxlPictureDialog(QWidget* parent = nullptr);

    /// Выбранный файл; пусто — файл не выбран.
    QString filePath() const;
    /// Байты выбранного файла; пусто, если файл не читается.
    QByteArray data() const;
    /// 0 — реальный размер, 1 — растянуть по рамке (значения поля макета).
    int pictureSize() const;

private:
    void chooseFile();
    void updatePreview();

    QLineEdit* path_ = nullptr;
    QLabel* preview_ = nullptr;
    QRadioButton* stretch_ = nullptr;
    QRadioButton* real_ = nullptr;
};

/// «Заполнение ячейки»: текст / параметр / шаблон, расшифровка.  Смысл макета
/// печати именно здесь (§5.6).
class MxlFillDialog : public QDialog {    Q_OBJECT

public:
    MxlFillDialog(v8::mxl::CellFill fill, const QString& text, const QString& details,
                  QWidget* parent = nullptr);

    v8::mxl::CellFill fill() const;
    QString text() const;
    QString details() const;

private:
    QRadioButton* text_ = nullptr;
    QRadioButton* parameter_ = nullptr;
    QRadioButton* template_ = nullptr;
    QPlainTextEdit* value_ = nullptr;
    QLineEdit* details_ = nullptr;
};

/// «Предпросмотр печати»: лист, разрезанный на страницы по параметрам печати и
/// разрывам.  Рисуется тем же раскладчиком и рендерером, что редактор; строки,
/// свёрнутые группировкой, печатаются как есть — сворачивание это свойство
/// просмотра, а не печати.
class MxlPrintPreviewDialog : public QDialog {
    Q_OBJECT

public:
    explicit MxlPrintPreviewDialog(const v8::mxl::Document& document,
                                   QWidget* parent = nullptr);

    /// Сколько страниц получилось (для тестов и подписи «Страница N из M»).
    int pageCount() const;
    int currentPage() const; // 1-based
    /// Диагностика раскладки страниц: размер страницы, поля, число страниц.
    QString pageSummary() const;

private:
    class Canvas;

    void showPage(int page); // 1-based
    void updateNavigation();

    Canvas* canvas_ = nullptr;
    QLabel* caption_ = nullptr;
    QPushButton* previous_ = nullptr;
    QPushButton* next_ = nullptr;
};

} // namespace v8::mxledit
