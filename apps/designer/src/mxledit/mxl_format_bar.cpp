#include "mxledit/mxl_format_bar.h"

#include <algorithm>

#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QToolButton>

#include "mxledit/mxl_layout.h"

namespace v8::mxledit {
namespace {

constexpr int kTenthsPerPoint = 10;

const char* const kFamilies[] = {"Arial",           "Arial Narrow", "Calibri",  "Cambria",
                                 "Courier New",     "Georgia",      "Segoe UI", "Tahoma",
                                 "Times New Roman", "Verdana"};

const int kSizes[] = {5, 6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72};

/// COLORREF (R | G<<8 | B<<16) модели → цвет Qt.
QColor toQColor(std::uint32_t rgb) {
    return QColor(static_cast<int>(rgb & 0xFF), static_cast<int>((rgb >> 8) & 0xFF),
                  static_cast<int>((rgb >> 16) & 0xFF));
}

void addSeparator(QHBoxLayout* layout, QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setFrameShape(QFrame::VLine);
    line->setFrameShadow(QFrame::Sunken);
    layout->addWidget(line);
}

/// Кнопка цвета: квадрат выбранного цвета в качестве значка.  «Авто» рисуется
/// белым с диагональю — иконки темы для этого нет.
void paintSwatch(QToolButton* button, const QColor& color, bool automatic) {
    QPixmap pixmap(14, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setPen(QColor(120, 120, 120));
    painter.setBrush(color.isValid() && !automatic ? color : QColor(Qt::white));
    painter.drawRect(0, 0, 13, 13);
    if (automatic) {
        painter.setPen(QColor(200, 40, 40));
        painter.drawLine(1, 12, 12, 1);
    }
    painter.end();
    button->setIcon(QIcon(pixmap));
}

} // namespace

MxlFormatBar::MxlFormatBar(QWidget* parent) : QWidget(parent) {
    build();
}

void MxlFormatBar::setPatchHandler(PatchHandler handler) {
    patchHandler_ = std::move(handler);
}

void MxlFormatBar::setDialogHandler(DialogHandler handler) {
    dialogHandler_ = std::move(handler);
}

void MxlFormatBar::build() {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    family_ = new QComboBox(this);
    family_->setObjectName(QStringLiteral("mxlFontFamily"));
    family_->setEditable(true);
    family_->setMinimumWidth(140);
    for (const char* name : kFamilies) {
        family_->addItem(QString::fromLatin1(name), QString::fromLatin1(name));
    }
    layout->addWidget(family_);

    size_ = new QComboBox(this);
    size_->setObjectName(QStringLiteral("mxlFontSize"));
    size_->setEditable(true);
    size_->setMinimumWidth(64);
    for (const int size : kSizes) {
        size_->addItem(QString::number(size), size * kTenthsPerPoint);
    }
    layout->addWidget(size_);

    bold_ = new QToolButton(this);
    bold_->setObjectName(QStringLiteral("mxlBold"));
    bold_->setText(QStringLiteral("Ж"));
    bold_->setCheckable(true);
    bold_->setToolTip(QStringLiteral("Полужирный"));
    {
        QFont font = bold_->font();
        font.setBold(true);
        bold_->setFont(font);
    }
    layout->addWidget(bold_);

    italic_ = new QToolButton(this);
    italic_->setObjectName(QStringLiteral("mxlItalic"));
    italic_->setText(QStringLiteral("К"));
    italic_->setCheckable(true);
    italic_->setToolTip(QStringLiteral("Курсив"));
    {
        QFont font = italic_->font();
        font.setItalic(true);
        italic_->setFont(font);
    }
    layout->addWidget(italic_);

    underline_ = new QToolButton(this);
    underline_->setObjectName(QStringLiteral("mxlUnderline"));
    underline_->setText(QStringLiteral("Ч"));
    underline_->setCheckable(true);
    underline_->setToolTip(QStringLiteral("Подчёркнутый"));
    {
        QFont font = underline_->font();
        font.setUnderline(true);
        underline_->setFont(font);
    }
    layout->addWidget(underline_);

    strikeout_ = new QToolButton(this);
    strikeout_->setObjectName(QStringLiteral("mxlStrikeout"));
    strikeout_->setText(QStringLiteral("З"));
    strikeout_->setCheckable(true);
    strikeout_->setToolTip(QStringLiteral("Зачёркнутый"));
    layout->addWidget(strikeout_);

    addSeparator(layout, this);

    textColor_ = new QToolButton(this);
    textColor_->setObjectName(QStringLiteral("mxlTextColor"));
    textColor_->setToolTip(QStringLiteral("Цвет текста (снять — в диалоге «Формат ячейки»)"));
    layout->addWidget(textColor_);

    fillColor_ = new QToolButton(this);
    fillColor_->setObjectName(QStringLiteral("mxlFillColor"));
    fillColor_->setToolTip(QStringLiteral("Цвет заливки (снять — в диалоге «Формат ячейки»)"));
    layout->addWidget(fillColor_);

    addSeparator(layout, this);

    borders_ = new QComboBox(this);
    borders_->setObjectName(QStringLiteral("mxlBorders"));
    borders_->setMinimumWidth(130);
    borders_->addItem(QStringLiteral("Нет границ"), 0);
    borders_->addItem(QStringLiteral("Все границы"), 1);
    borders_->addItem(QStringLiteral("Внешние границы"), 2);
    borders_->addItem(QStringLiteral("Внутренние границы"), 3);
    borders_->addItem(QStringLiteral("Левая граница"), 4);
    borders_->addItem(QStringLiteral("Правая граница"), 5);
    borders_->addItem(QStringLiteral("Верхняя граница"), 6);
    borders_->addItem(QStringLiteral("Нижняя граница"), 7);
    layout->addWidget(borders_);

    hAlign_ = new QComboBox(this);
    hAlign_->setObjectName(QStringLiteral("mxlHAlign"));
    hAlign_->setMinimumWidth(110);
    hAlign_->addItem(QStringLiteral("По левому краю"), 0);
    hAlign_->addItem(QStringLiteral("По центру"), 6);
    hAlign_->addItem(QStringLiteral("По правому краю"), 2);
    hAlign_->addItem(QStringLiteral("По ширине"), 4);
    layout->addWidget(hAlign_);

    vAlign_ = new QComboBox(this);
    vAlign_->setObjectName(QStringLiteral("mxlVAlign"));
    vAlign_->setMinimumWidth(110);
    vAlign_->addItem(QStringLiteral("По верхнему краю"), 0);
    vAlign_->addItem(QStringLiteral("По центру"), 24);
    vAlign_->addItem(QStringLiteral("По нижнему краю"), 8);
    layout->addWidget(vAlign_);

    wrap_ = new QComboBox(this);
    wrap_->setObjectName(QStringLiteral("mxlWrap"));
    wrap_->setMinimumWidth(110);
    wrap_->addItem(QStringLiteral("Авто"), 0);
    wrap_->addItem(QStringLiteral("Обрезать"), 1);
    wrap_->addItem(QStringLiteral("Забивать"), 2);
    wrap_->addItem(QStringLiteral("Переносить"), 3);
    layout->addWidget(wrap_);

    rotate_ = new QComboBox(this);
    rotate_->setObjectName(QStringLiteral("mxlRotate"));
    rotate_->setMinimumWidth(90);
    rotate_->addItem(QStringLiteral("0°"), 0);
    rotate_->addItem(QStringLiteral("90°"), 900);
    rotate_->addItem(QStringLiteral("180°"), 1800);
    rotate_->addItem(QStringLiteral("270°"), 2700);
    layout->addWidget(rotate_);

    addSeparator(layout, this);

    const auto addDialogButton = [this, layout](const QString& text, const QString& name,
                                                MxlFormatDialog dialog) {
        auto* button = new QToolButton(this);
        button->setObjectName(name);
        button->setText(text);
        button->setToolTip(text);
        connect(button, &QToolButton::clicked, this, [this, dialog] {
            if (dialogHandler_) {
                dialogHandler_(dialog);
            }
        });
        layout->addWidget(button);
    };
    addDialogButton(QStringLiteral("Формат…"), QStringLiteral("mxlFormatDialog"),
                    MxlFormatDialog::CellFormat);
    addDialogButton(QStringLiteral("Число…"), QStringLiteral("mxlNumberDialog"),
                    MxlFormatDialog::NumberFormat);
    addDialogButton(QStringLiteral("Заполнение…"), QStringLiteral("mxlFillDialog"),
                    MxlFormatDialog::Fill);
    layout->addStretch(1);

    connect(family_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
        if (updating_ || text.isEmpty()) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.fontFamilySet = true;
        patch.fontFamily = fromQString(text);
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Шрифт"));
        }
    });
    connect(size_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
        if (updating_ || text.isEmpty()) {
            return;
        }
        bool ok = false;
        const int points = text.toInt(&ok);
        if (!ok || points <= 0) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.fontSizeSet = true;
        patch.fontSizeTenthPt = points * kTenthsPerPoint;
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Размер шрифта"));
        }
    });
    connect(bold_, &QToolButton::toggled, this, [this](bool on) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.bold = on;
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Начертание"));
        }
    });
    connect(italic_, &QToolButton::toggled, this, [this](bool on) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.italic = on;
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Начертание"));
        }
    });
    connect(underline_, &QToolButton::toggled, this, [this](bool on) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.underline = on;
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Начертание"));
        }
    });
    connect(strikeout_, &QToolButton::toggled, this, [this](bool on) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.strikeout = on;
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Начертание"));
        }
    });
    connect(textColor_, &QToolButton::clicked, this, [this] {
        const QColor color = QColorDialog::getColor(Qt::black, this, QStringLiteral("Цвет текста"));
        if (!color.isValid()) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.textColor = static_cast<std::uint32_t>(color.red()) |
                          (static_cast<std::uint32_t>(color.green()) << 8) |
                          (static_cast<std::uint32_t>(color.blue()) << 16);
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Цвет текста"));
        }
    });
    connect(fillColor_, &QToolButton::clicked, this, [this] {
        const QColor color =
            QColorDialog::getColor(Qt::white, this, QStringLiteral("Цвет заливки"));
        if (!color.isValid()) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.fillColor = static_cast<std::uint32_t>(color.red()) |
                          (static_cast<std::uint32_t>(color.green()) << 8) |
                          (static_cast<std::uint32_t>(color.blue()) << 16);
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Цвет заливки"));
        }
    });
    connect(borders_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.borders.kind = 1;
        patch.borders.thickness = 1;
        switch (borders_->currentData().toInt()) {
        case 0:
            patch.borders.clear = true;
            break;
        case 1:
            patch.borders.all = true;
            break;
        case 2:
            patch.borders.outer = true;
            break;
        case 3:
            patch.borders.inner = true;
            break;
        case 4:
            patch.borders.left = true;
            break;
        case 5:
            patch.borders.right = true;
            break;
        case 6:
            patch.borders.top = true;
            break;
        case 7:
            patch.borders.bottom = true;
            break;
        default:
            return;
        }
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Границы"));
        }
    });
    connect(hAlign_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.horizontalAlign = hAlign_->currentData().toInt();
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Выравнивание"));
        }
    });
    connect(vAlign_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.verticalAlign = vAlign_->currentData().toInt();
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Выравнивание"));
        }
    });
    connect(wrap_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.textControl = wrap_->currentData().toInt();
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Перенос текста"));
        }
    });
    connect(rotate_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (updating_) {
            return;
        }
        v8::mxl::FormatPatch patch;
        patch.orientation = rotate_->currentData().toInt();
        if (patchHandler_) {
            patchHandler_(patch, QStringLiteral("Поворот текста"));
        }
    });

    textColor_->setIcon(QIcon());
    paintSwatch(textColor_, QColor(Qt::black), false);
    paintSwatch(fillColor_, QColor(Qt::white), true);
}

void MxlFormatBar::setFormat(const v8::mxl::Document& document, const v8::mxl::CellFormat& format,
                             const v8::mxl::FontSpec& font) {
    updating_ = true;
    const QSignalBlocker familyBlock(family_);
    const QSignalBlocker sizeBlock(size_);
    const QSignalBlocker boldBlock(bold_);
    const QSignalBlocker italicBlock(italic_);
    const QSignalBlocker underlineBlock(underline_);
    const QSignalBlocker strikeoutBlock(strikeout_);
    const QSignalBlocker bordersBlock(borders_);
    const QSignalBlocker hAlignBlock(hAlign_);
    const QSignalBlocker vAlignBlock(vAlign_);
    const QSignalBlocker wrapBlock(wrap_);
    const QSignalBlocker rotateBlock(rotate_);

    if (!font.family.empty()) {
        const QString family = toQString(font.family);
        int index = family_->findText(family);
        if (index < 0) {
            family_->insertItem(0, family, family);
            index = 0;
        }
        family_->setCurrentIndex(index);
    }
    int sizeIndex = size_->findData(font.sizeTenthPt);
    if (sizeIndex < 0) {
        const int points = std::max(1, font.sizeTenthPt / kTenthsPerPoint);
        size_->insertItem(0, QString::number(points), points * kTenthsPerPoint);
        sizeIndex = 0;
    }
    size_->setCurrentIndex(sizeIndex);
    bold_->setChecked(font.bold);
    italic_->setChecked(font.italic);
    underline_->setChecked(font.underline);
    strikeout_->setChecked(font.strikeout);

    std::uint32_t rgb = 0;
    const bool textRgb = format.textColor >= 0 && document.colorAt(format.textColor, &rgb);
    paintSwatch(textColor_, textRgb ? toQColor(rgb) : QColor(), !textRgb);
    rgb = 0;
    const bool fillRgb = format.bgColor >= 0 && document.colorAt(format.bgColor, &rgb);
    paintSwatch(fillColor_, fillRgb ? toQColor(rgb) : QColor(), !fillRgb);

    // Узор, стиль и толщина линий в панели не показываются: это свойства
    // диалога формата.  Панель показывает только «границы есть/нет».
    const bool hasBorders = format.borderLeft >= 0 || format.borderTop >= 0 ||
                            format.borderRight >= 0 || format.borderBottom >= 0;
    borders_->setCurrentIndex(hasBorders ? 1 : 0);

    const auto selectData = [](QComboBox* combo, int value) {
        const int index = combo->findData(value);
        if (index >= 0) {
            combo->setCurrentIndex(index);
        }
    };
    selectData(hAlign_, format.hAlign >= 0 ? format.hAlign : 0);
    selectData(vAlign_, format.vAlign >= 0 ? format.vAlign : 0);
    selectData(wrap_, format.textControl >= 0 ? format.textControl : 0);
    selectData(rotate_, format.orientation > 0 ? format.orientation : 0);

    updating_ = false;
}

} // namespace v8::mxledit
