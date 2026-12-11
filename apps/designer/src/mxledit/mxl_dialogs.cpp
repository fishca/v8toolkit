#include "mxledit/mxl_dialogs.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include <QChar>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRgb>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QVariant>

#include "mxledit/mxl_layout.h"
#include "mxledit/mxl_render.h"
#include "shell/chrome.h"

namespace v8::mxledit {
namespace {

constexpr int kTenthsPerPoint = 10;
constexpr int kTenthsPerDegree = 10;

/// Семейства, которые диалог предлагает списком.  Набор повторяет Конфигуратор
/// 1С: имя можно набрать и руками, но ходовые шрифты макета печати должны
/// выбираться без клавиатуры.
const char* const kFamilies[] = {"Arial",           "Arial Narrow", "Calibri",  "Cambria",
                                 "Courier New",     "Georgia",      "Segoe UI", "Tahoma",
                                 "Times New Roman", "Verdana"};

const int kSizes[] = {5, 6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 36, 48, 72};

/// Пресеты числового и датового формата: одни и те же подписи и строки в обоих
/// диалогах, иначе выбор в одном месте не читался бы в другом.  nullptr в
/// `pattern` — «своя строка»: заготовки нет, текст живёт в поле ввода.
struct NumberPreset {
    const char* title;
    const char* pattern;
};

constexpr NumberPreset kNumberPresets[] = {
    {"Нет", ""},
    {"Число с двумя знаками", "ЧЦ=15; ЧДЦ=2"},
    {"Целое число", "ЧЦ=15; ЧДЦ=0"},
    {"Дата", "ДФ=dd.MM.yyyy"},
    {"Дата и время", "ДФ='dd.MM.yyyy HH:mm:ss'"},
    {"Своя строка", nullptr},
};

constexpr int kNumberNone = 0;
constexpr int kNumberCustom = 5;

/// Коды пресетов рамок повторяют `BorderPatch`, чтобы `patch()` читал их без
/// второй таблицы соответствий.
constexpr int kBorderClear = 0;
constexpr int kBorderAll = 1;
constexpr int kBorderOuter = 2;
constexpr int kBorderInner = 3;
constexpr int kBorderLeft = 4;
constexpr int kBorderRight = 5;
constexpr int kBorderTop = 6;
constexpr int kBorderBottom = 7;

/// Базовые цвета всех списков цвета.  В данных пункта лежит COLORREF
/// (R | G<<8 | B<<16) — именно то, что ждёт `FormatPatch`.
struct BasicColor {
    const char* title;
    QRgb rgb;
};

constexpr BasicColor kBasicColors[] = {
    {"чёрный", qRgb(0, 0, 0)},         {"белый", qRgb(255, 255, 255)},
    {"красный", qRgb(255, 0, 0)},      {"зелёный", qRgb(0, 128, 0)},
    {"синий", qRgb(0, 0, 255)},        {"жёлтый", qRgb(255, 255, 0)},
    {"серый", qRgb(128, 128, 128)},    {"тёмно-серый", qRgb(64, 64, 64)},
    {"оранжевый", qRgb(255, 165, 0)},  {"фиолетовый", qRgb(128, 0, 128)},
    {"бирюзовый", qRgb(0, 128, 128)},  {"розовый", qRgb(255, 192, 203)},
    {"коричневый", qRgb(165, 42, 42)}, {"светло-серый", qRgb(211, 211, 211)},
    {"тёмно-синий", qRgb(0, 0, 128)},  {"салатовый", qRgb(144, 238, 144)},
};

/// COLORREF модели: байты идут в обратном порядке относительно QRgb
/// (0xAARRGGBB), а альфа в COLORREF не входит.
std::uint32_t colorRefOf(QRgb rgb) {
    return static_cast<std::uint32_t>(qRed(rgb)) | (static_cast<std::uint32_t>(qGreen(rgb)) << 8) |
           (static_cast<std::uint32_t>(qBlue(rgb)) << 16);
}

/// «Авто» и базовые цвета — один и тот же набор в каждом списке цвета.
void addColorItems(QComboBox* combo) {
    combo->addItem(QStringLiteral("Авто"));
    for (const BasicColor& color : kBasicColors) {
        combo->addItem(QString::fromUtf8(color.title), QVariant::fromValue(colorRefOf(color.rgb)));
    }
}

/// Выбрать цвет по индексу таблицы цветов документа.  Цвет, которого нет в
/// списке, показывается отдельным пунктом: иначе первое же «ОК» молча
/// заменило бы его ближайшим из списка.
void selectColorItem(QComboBox* combo, const v8::mxl::Document& document, int index) {
    std::uint32_t rgb = 0;
    if (index < 0 || !document.colorAt(index, &rgb)) {
        // Индекс не задан или ссылается на стиль: `colorAt` такой цвет не
        // раскрывает, и диалог показывает «Авто».
        combo->setCurrentIndex(0);
        return;
    }
    const int found = combo->findData(QVariant::fromValue(rgb));
    if (found >= 0) {
        combo->setCurrentIndex(found);
        return;
    }
    combo->addItem(QStringLiteral("Свой цвет"), QVariant::fromValue(rgb));
    combo->setCurrentIndex(combo->count() - 1);
}

/// Цвет выбранного пункта.  false — «Авто»: цвет надо снять, а не заменить.
bool selectedColor(const QComboBox& combo, std::uint32_t* rgb) {
    bool ok = false;
    const std::uint32_t value = combo.currentData().toUInt(&ok);
    if (!ok) {
        return false;
    }
    *rgb = value;
    return true;
}

/// Пресеты в списке: у «своей строки» данных нет — её текст живёт в поле.
void addNumberPresets(QComboBox* combo) {
    for (const NumberPreset& preset : kNumberPresets) {
        if (preset.pattern == nullptr) {
            combo->addItem(QString::fromUtf8(preset.title));
            continue;
        }
        combo->addItem(QString::fromUtf8(preset.title), QString::fromUtf8(preset.pattern));
    }
}

/// Пункт списка по строке формата.  Формат, которого нет среди заготовок,
/// открывается как «своя строка» — так он не теряется при правке.
int presetForPattern(const QString& pattern) {
    if (pattern.trimmed().isEmpty()) {
        return kNumberNone;
    }
    for (int index = kNumberNone + 1; index < kNumberCustom; ++index) {
        if (QString::fromUtf8(kNumberPresets[index].pattern) == pattern) {
            return index;
        }
    }
    return kNumberCustom;
}

/// Подпись кегля: целые пункты пишутся без дробной части, нецелые — с одним
/// знаком, как их показывает Конфигуратор.
QString pointsText(int tenths) {
    if (tenths % kTenthsPerPoint == 0) {
        return QString::number(tenths / kTenthsPerPoint);
    }
    return QString::number(tenths / 10.0, 'f', 1);
}

/// Кегль из редактируемого списка.  Пункты хранят десятые доли в данных, а
/// набранное с клавиатуры число в данные не попадает — его разбираем здесь.
/// Неразобранное поле даёт стандартный кегль 1С: нулевого шрифта модель не знает.
int fontSizeTenths(const QComboBox& combo) {
    bool ok = false;
    const int stored = combo.currentData().toInt(&ok);
    if (ok) {
        return stored;
    }
    QString text = combo.currentText().trimmed();
    text.replace(QLatin1Char(','), QLatin1Char('.'));
    const double points = text.toDouble(&ok);
    return ok && points > 0.0 ? qRound(points * kTenthsPerPoint) : kStandardFontTenthPt;
}

/// Выбрать пункт по значению в данных; значения нет в списке — выбор остаётся
/// на первом пункте, он же значение по умолчанию у каждого списка.
void selectData(QComboBox* combo, const QVariant& data) {
    const int index = combo->findData(data);
    if (index >= 0) {
        combo->setCurrentIndex(index);
    }
}

/// 0-based границы области из пары полей.  Пользователь может ввести нижнюю
/// границу меньше верхней, а модель ждёт упорядоченный интервал — поэтому
/// значения меняются местами.
std::pair<int, int> orderedRange(const QSpinBox& begin, const QSpinBox& end) {
    int first = begin.value() - 1;
    int last = end.value() - 1;
    if (last < first) {
        std::swap(first, last);
    }
    return {first, last};
}

} // namespace

MxlCellFormatDialog::MxlCellFormatDialog(const v8::mxl::Document& document,
                                         const v8::mxl::CellFormat& format,
                                         const v8::mxl::FontSpec& font, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Формат ячейки"));
    setModal(true);
    // Пять разделов видны сразу: без заданной ширины окно прыгает при
    // переключении фокуса и режет подписи на узком экране.
    setMinimumWidth(560);
    auto* layout = new QVBoxLayout(this);

    auto* fontGroup = new QGroupBox(QStringLiteral("Шрифт"), this);
    auto* fontLayout = new QFormLayout(fontGroup);

    family_ = new QComboBox(fontGroup);
    family_->setEditable(true);
    for (const char* name : kFamilies) {
        family_->addItem(QString::fromLatin1(name));
    }
    // Семейство из документа может быть любым: без своего пункта первое же
    // «ОК» подменило бы шрифт первым из списка.
    if (!font.family.empty()) {
        const QString family = toQString(font.family);
        int familyIndex = family_->findText(family, Qt::MatchFixedString);
        if (familyIndex < 0) {
            family_->insertItem(0, family);
            familyIndex = 0;
        }
        family_->setCurrentIndex(familyIndex);
    }
    fontLayout->addRow(QStringLiteral("Шрифт:"), family_);

    size_ = new QComboBox(fontGroup);
    size_->setEditable(true);
    for (const int points : kSizes) {
        size_->addItem(QString::number(points), points * kTenthsPerPoint);
    }
    // Кегль из документа не обязан быть в списке: свой пункт нужен, чтобы
    // открытие диалога не меняло размер шрифта.
    const int tenths = font.sizeTenthPt > 0 ? font.sizeTenthPt : kStandardFontTenthPt;
    int sizeIndex = size_->findData(tenths);
    if (sizeIndex < 0) {
        size_->insertItem(0, pointsText(tenths), tenths);
        sizeIndex = 0;
    }
    size_->setCurrentIndex(sizeIndex);
    fontLayout->addRow(QStringLiteral("Размер:"), size_);

    bold_ = new QCheckBox(QStringLiteral("Полужирный"), fontGroup);
    bold_->setChecked(font.bold);
    italic_ = new QCheckBox(QStringLiteral("Курсив"), fontGroup);
    italic_->setChecked(font.italic);
    underline_ = new QCheckBox(QStringLiteral("Подчёркнутый"), fontGroup);
    underline_->setChecked(font.underline);
    strikeout_ = new QCheckBox(QStringLiteral("Зачёркнутый"), fontGroup);
    strikeout_->setChecked(font.strikeout);
    // Подписи начертаниям не нужны: они стоят под полем шрифта и читаются как
    // его продолжение, а строк в форме становится меньше.
    fontLayout->addRow(bold_);
    fontLayout->addRow(italic_);
    fontLayout->addRow(underline_);
    fontLayout->addRow(strikeout_);
    layout->addWidget(fontGroup);

    auto* colorGroup = new QGroupBox(QStringLiteral("Цвет текста и заливка"), this);
    auto* colorLayout = new QFormLayout(colorGroup);
    textColor_ = new QComboBox(colorGroup);
    addColorItems(textColor_);
    selectColorItem(textColor_, document, format.textColor);
    colorLayout->addRow(QStringLiteral("Цвет текста:"), textColor_);

    fillColor_ = new QComboBox(colorGroup);
    addColorItems(fillColor_);
    selectColorItem(fillColor_, document, format.bgColor);
    colorLayout->addRow(QStringLiteral("Цвет заливки:"), fillColor_);

    pattern_ = new QComboBox(colorGroup);
    pattern_->addItem(QStringLiteral("Нет узора"), 255);
    pattern_->addItem(QStringLiteral("Сплошной"), 0);
    for (int hatch = 1; hatch <= 17; ++hatch) {
        pattern_->addItem(QStringLiteral("Штриховка %1").arg(hatch), hatch);
    }
    // В модели «узора нет» — и -1 (не задан), и 255; в списке у них один пункт.
    const int pattern = format.pattern >= 0 && format.pattern <= 17 ? format.pattern : 255;
    selectData(pattern_, QVariant(pattern));
    colorLayout->addRow(QStringLiteral("Узор:"), pattern_);

    patternColor_ = new QComboBox(colorGroup);
    addColorItems(patternColor_);
    selectColorItem(patternColor_, document, format.patternColor);
    colorLayout->addRow(QStringLiteral("Цвет узора:"), patternColor_);
    layout->addWidget(colorGroup);

    auto* alignGroup = new QGroupBox(QStringLiteral("Выравнивание"), this);
    auto* alignLayout = new QFormLayout(alignGroup);
    hAlign_ = new QComboBox(alignGroup);
    hAlign_->addItem(QStringLiteral("По левому краю"), 0);
    hAlign_->addItem(QStringLiteral("По центру"), 6);
    hAlign_->addItem(QStringLiteral("По правому краю"), 2);
    hAlign_->addItem(QStringLiteral("По ширине"), 4);
    selectData(hAlign_, QVariant(format.hAlign));
    alignLayout->addRow(QStringLiteral("По горизонтали:"), hAlign_);

    vAlign_ = new QComboBox(alignGroup);
    vAlign_->addItem(QStringLiteral("По верхнему краю"), 0);
    vAlign_->addItem(QStringLiteral("По центру"), 24);
    vAlign_->addItem(QStringLiteral("По нижнему краю"), 8);
    selectData(vAlign_, QVariant(format.vAlign));
    alignLayout->addRow(QStringLiteral("По вертикали:"), vAlign_);

    wrap_ = new QComboBox(alignGroup);
    wrap_->addItem(QStringLiteral("Авто"), 0);
    wrap_->addItem(QStringLiteral("Обрезать"), 1);
    wrap_->addItem(QStringLiteral("Забивать"), 2);
    wrap_->addItem(QStringLiteral("Переносить"), 3);
    selectData(wrap_, QVariant(format.textControl));
    alignLayout->addRow(QStringLiteral("Текст:"), wrap_);

    rotate_ = new QSpinBox(alignGroup);
    rotate_->setRange(0, 270);
    rotate_->setSingleStep(90);
    rotate_->setSuffix(QStringLiteral("°"));
    const int rotation = format.orientation > 0 ? format.orientation / kTenthsPerDegree : 0;
    rotate_->setValue(rotation);
    alignLayout->addRow(QStringLiteral("Поворот:"), rotate_);
    layout->addWidget(alignGroup);

    auto* borderGroup = new QGroupBox(QStringLiteral("Границы"), this);
    auto* borderLayout = new QFormLayout(borderGroup);
    borderPreset_ = new QComboBox(borderGroup);
    borderPreset_->addItem(QStringLiteral("Нет границ"), kBorderClear);
    borderPreset_->addItem(QStringLiteral("Все границы"), kBorderAll);
    borderPreset_->addItem(QStringLiteral("Внешние"), kBorderOuter);
    borderPreset_->addItem(QStringLiteral("Внутренние"), kBorderInner);
    borderPreset_->addItem(QStringLiteral("Левая"), kBorderLeft);
    borderPreset_->addItem(QStringLiteral("Правая"), kBorderRight);
    borderPreset_->addItem(QStringLiteral("Верхняя"), kBorderTop);
    borderPreset_->addItem(QStringLiteral("Нижняя"), kBorderBottom);
    borderLayout->addRow(QStringLiteral("Рамки:"), borderPreset_);

    borderStyle_ = new QComboBox(borderGroup);
    borderStyle_->addItem(QStringLiteral("Сплошная"), 1);
    borderStyle_->addItem(QStringLiteral("Точечная"), 2);
    borderStyle_->addItem(QStringLiteral("Двойная"), 3);
    borderStyle_->addItem(QStringLiteral("Редкий пунктир"), 4);
    borderLayout->addRow(QStringLiteral("Линия:"), borderStyle_);

    borderThickness_ = new QSpinBox(borderGroup);
    borderThickness_->setRange(0, 8);
    borderLayout->addRow(QStringLiteral("Толщина:"), borderThickness_);

    borderColor_ = new QComboBox(borderGroup);
    addColorItems(borderColor_);
    selectColorItem(borderColor_, document, format.bordersColor);
    borderLayout->addRow(QStringLiteral("Цвет линии:"), borderColor_);

    // Стороны одной ячейки к пресету не сводятся: у диапазона не видно, какие
    // из них были заданы.  Поэтому любая заданная сторона читается как «Все
    // границы» — диалог не угадывает, а показывает пресет целиком.
    bool hasBorders = false;
    int lineIndex = -1;
    const int borderLines[] = {format.borderLeft, format.borderTop, format.borderRight,
                               format.borderBottom};
    for (const int border : borderLines) {
        if (border < 0) {
            continue;
        }
        hasBorders = true;
        if (lineIndex < 0 && border < static_cast<int>(document.lines.size())) {
            lineIndex = border;
        }
    }
    selectData(borderPreset_, QVariant(hasBorders ? kBorderAll : kBorderClear));
    if (lineIndex >= 0) {
        const v8::mxl::LineStyle& line = document.lines[static_cast<std::size_t>(lineIndex)];
        selectData(borderStyle_, QVariant(line.kind));
        borderThickness_->setValue(line.thickness);
    }
    layout->addWidget(borderGroup);

    auto* numberGroup = new QGroupBox(QStringLiteral("Числовой формат"), this);
    auto* numberLayout = new QFormLayout(numberGroup);
    numberPreset_ = new QComboBox(numberGroup);
    addNumberPresets(numberPreset_);
    numberLayout->addRow(QStringLiteral("Формат:"), numberPreset_);

    const v8::mxl::DataFormat* dataFormat = document.dataFormatAt(format.numberFormat);
    const QString numberPattern =
        dataFormat != nullptr ? toQString(dataFormat->pattern) : QString();
    numberPattern_ = new QLineEdit(numberGroup);
    numberPattern_->setText(numberPattern);
    numberLayout->addRow(QStringLiteral("Строка:"), numberPattern_);

    const int numberPreset = presetForPattern(numberPattern);
    numberPattern_->setEnabled(numberPreset == kNumberCustom);
    // Своя строка включается только своим пунктом: у пресета поле не правится,
    // иначе выбранный пресет разошёлся бы с собранной строкой.
    connect(numberPreset_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                numberPattern_->setEnabled(index == kNumberCustom);
                if (index != kNumberCustom) {
                    numberPattern_->setText(numberPreset_->itemData(index).toString());
                }
            });
    numberPreset_->setCurrentIndex(numberPreset);

    markNegatives_ = new QCheckBox(QStringLiteral("Отмечать отрицательные"), numberGroup);
    markNegatives_->setChecked(format.markNegatives);
    numberLayout->addRow(markNegatives_);
    layout->addWidget(numberGroup);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

v8::mxl::FormatPatch MxlCellFormatDialog::patch() const {
    // Диалог задаёт формат целиком, поэтому в правку уходят все поля: иначе
    // снятое в диалоге начертание осталось бы у ячейки.
    v8::mxl::FormatPatch result;
    result.fontFamilySet = true;
    result.fontFamily = family_->currentText().toStdU16String();
    result.fontSizeSet = true;
    result.fontSizeTenthPt = fontSizeTenths(*size_);
    result.bold = bold_->isChecked();
    result.italic = italic_->isChecked();
    result.underline = underline_->isChecked();
    result.strikeout = strikeout_->isChecked();

    std::uint32_t rgb = 0;
    if (selectedColor(*textColor_, &rgb)) {
        result.textColor = rgb;
    } else {
        result.clearTextColor = true;
    }
    if (selectedColor(*fillColor_, &rgb)) {
        result.fillColor = rgb;
    } else {
        result.clearFillColor = true;
    }
    if (selectedColor(*patternColor_, &rgb)) {
        result.patternColor = rgb;
    } else {
        result.clearPatternColor = true;
    }
    result.pattern = pattern_->currentData().toInt();

    result.horizontalAlign = hAlign_->currentData().toInt();
    result.verticalAlign = vAlign_->currentData().toInt();
    result.textControl = wrap_->currentData().toInt();
    result.orientation = rotate_->value() * kTenthsPerDegree;

    result.borders.kind = borderStyle_->currentData().toInt();
    result.borders.thickness = borderThickness_->value();
    if (selectedColor(*borderColor_, &rgb)) {
        result.borders.hasColor = true;
        result.borders.color = rgb;
    }
    // Снятие рамок и их стороны взаимоисключающие: «Нет границ» не должен нести
    // ещё и флаги сторон, иначе `BorderPatch` стал бы двусмысленным.
    switch (borderPreset_->currentData().toInt()) {
    case kBorderClear:
        result.borders.clear = true;
        break;
    case kBorderAll:
        result.borders.all = true;
        break;
    case kBorderOuter:
        result.borders.outer = true;
        break;
    case kBorderInner:
        result.borders.inner = true;
        break;
    case kBorderLeft:
        result.borders.left = true;
        break;
    case kBorderRight:
        result.borders.right = true;
        break;
    case kBorderTop:
        result.borders.top = true;
        break;
    case kBorderBottom:
        result.borders.bottom = true;
        break;
    default:
        break;
    }

    const int preset = numberPreset_->currentIndex();
    if (preset == kNumberNone) {
        result.clearNumberFormat = true;
    } else {
        result.numberSet = true;
        result.numberPattern = preset == kNumberCustom
                                   ? numberPattern_->text().toStdU16String()
                                   : numberPreset_->itemData(preset).toString().toStdU16String();
        result.numberLanguage = u"ru";
    }
    result.markNegatives = markNegatives_->isChecked();
    return result;
}

MxlNumberFormatDialog::MxlNumberFormatDialog(const std::u16string& pattern, bool markNegatives,
                                             QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Числовой формат"));
    setModal(true);
    setMinimumWidth(380);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();

    preset_ = new QComboBox(this);
    addNumberPresets(preset_);
    pattern_ = new QLineEdit(this);
    markNegatives_ = new QCheckBox(QStringLiteral("Отмечать отрицательные"), this);
    markNegatives_->setChecked(markNegatives);
    fields->addRow(QStringLiteral("Формат:"), preset_);
    fields->addRow(QStringLiteral("Строка:"), pattern_);
    layout->addLayout(fields);
    layout->addWidget(markNegatives_);

    const QString text = toQString(pattern);
    const int preset = presetForPattern(text);
    pattern_->setText(text);
    pattern_->setEnabled(preset == kNumberCustom);
    // У пресета строку править нечего: поле показывает строку, которая уйдёт в
    // модель, а ввод включается только у «своей строки».
    connect(preset_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        pattern_->setEnabled(index == kNumberCustom);
        if (index != kNumberCustom) {
            pattern_->setText(preset_->itemData(index).toString());
        }
    });
    preset_->setCurrentIndex(preset);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

bool MxlNumberFormatDialog::isNone() const {
    return preset_->currentIndex() == kNumberNone;
}

std::u16string MxlNumberFormatDialog::pattern() const {
    if (preset_->currentIndex() == kNumberCustom) {
        return pattern_->text().toStdU16String();
    }
    return preset_->currentData().toString().toStdU16String();
}

bool MxlNumberFormatDialog::markNegatives() const {
    return markNegatives_->isChecked();
}

MxlPrintDialog::MxlPrintDialog(const v8::mxl::PrintSettings& settings, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Параметры печати"));
    setModal(true);
    setMinimumWidth(420);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();

    pageSize_ = new QComboBox(this);
    pageSize_->addItem(QStringLiteral("A4"), QStringLiteral("A4"));
    pageSize_->addItem(QStringLiteral("A3"), QStringLiteral("A3"));
    pageSize_->addItem(QStringLiteral("A5"), QStringLiteral("A5"));
    pageSize_->addItem(QStringLiteral("Letter"), QStringLiteral("Letter"));
    pageSize_->addItem(QStringLiteral("Legal"), QStringLiteral("Legal"));
    pageSize_->addItem(QStringLiteral("Пользовательский"), QString());
    // Размер, которого нет среди пресетов, добавляется отдельным пунктом: без
    // него «ОК» молча заменил бы его размером по умолчанию.
    const QString pageSize = toQString(settings.pageSize);
    int pageSizeIndex = pageSize_->findData(pageSize);
    if (pageSizeIndex < 0) {
        pageSize_->addItem(pageSize, pageSize);
        pageSizeIndex = pageSize_->count() - 1;
    }
    pageSize_->setCurrentIndex(pageSizeIndex);
    fields->addRow(QStringLiteral("Размер страницы:"), pageSize_);

    orientation_ = new QComboBox(this);
    orientation_->addItem(QStringLiteral("Книжная"), 1);
    orientation_->addItem(QStringLiteral("Альбомная"), 2);
    // В модели 1 — книжная, 2 — альбомная; иное значение считается книжной.
    orientation_->setCurrentIndex(settings.orientation == 2 ? 1 : 0);
    fields->addRow(QStringLiteral("Ориентация:"), orientation_);

    scale_ = new QSpinBox(this);
    scale_->setRange(1, 1000);
    scale_->setSuffix(QStringLiteral(" %"));
    scale_->setValue(settings.scale);
    fields->addRow(QStringLiteral("Масштаб:"), scale_);

    // Поля в документе дробные, а спинбокс целый: диалог правит целые
    // миллиметры — сотые доли в макете печати всё равно неразличимы.
    const auto addMargin = [this, fields](const QString& title, double value) {
        auto* spin = new QSpinBox(this);
        spin->setRange(0, 200);
        spin->setSuffix(QStringLiteral(" мм"));
        spin->setValue(qRound(value));
        fields->addRow(title, spin);
        return spin;
    };
    top_ = addMargin(QStringLiteral("Верхнее поле:"), settings.topMarginMm);
    bottom_ = addMargin(QStringLiteral("Нижнее поле:"), settings.bottomMarginMm);
    left_ = addMargin(QStringLiteral("Левое поле:"), settings.leftMarginMm);
    right_ = addMargin(QStringLiteral("Правое поле:"), settings.rightMarginMm);
    header_ = addMargin(QStringLiteral("Верхний колонтитул:"), settings.headerMm);
    footer_ = addMargin(QStringLiteral("Нижний колонтитул:"), settings.footerMm);
    layout->addLayout(fields);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

v8::mxl::PrintSettings MxlPrintDialog::settings() const {
    v8::mxl::PrintSettings result;
    result.valid = true;
    result.edited = true;
    result.pageSize = pageSize_->currentData().toString().toStdU16String();
    result.orientation = orientation_->currentData().toInt();
    result.scale = scale_->value();
    result.topMarginMm = static_cast<double>(top_->value());
    result.bottomMarginMm = static_cast<double>(bottom_->value());
    result.leftMarginMm = static_cast<double>(left_->value());
    result.rightMarginMm = static_cast<double>(right_->value());
    result.headerMm = static_cast<double>(header_->value());
    result.footerMm = static_cast<double>(footer_->value());
    // Пользовательский размер страницы и нераспознанные пары диалог пока не
    // правит: 0 в pageWidthMm/pageHeightMm — «размер не задан», extra пуст.
    // Сохранить их негде: в заголовке диалога нет полей для исходных настроек.
    return result;
}

MxlAreaDialog::MxlAreaDialog(const QString& name, int top, int left, int bottom, int right,
                             QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Свойства области"));
    setModal(true);
    setMinimumWidth(380);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();

    name_ = new QLineEdit(this);
    name_->setText(name);
    fields->addRow(QStringLiteral("Имя:"), name_);

    type_ = new QComboBox(this);
    type_->addItem(QStringLiteral("Строки"), static_cast<int>(v8::mxl::NamedArea::Type::Rows));
    type_->addItem(QStringLiteral("Колонки"), static_cast<int>(v8::mxl::NamedArea::Type::Columns));
    type_->addItem(QStringLiteral("Прямоугольник"),
                   static_cast<int>(v8::mxl::NamedArea::Type::Rectangle));
    // Вид области конструктор не передаёт: он восстанавливается по границам —
    // у области строк нет колонок, у области колонок нет строк (-1).
    int areaType = static_cast<int>(v8::mxl::NamedArea::Type::Rectangle);
    if (left < 0 && right < 0) {
        areaType = static_cast<int>(v8::mxl::NamedArea::Type::Rows);
    } else if (top < 0 && bottom < 0) {
        areaType = static_cast<int>(v8::mxl::NamedArea::Type::Columns);
    }
    selectData(type_, QVariant(areaType));
    fields->addRow(QStringLiteral("Тип:"), type_);

    top_ = new QSpinBox(this);
    top_->setRange(1, 1000000);
    top_->setValue(top + 1);
    fields->addRow(QStringLiteral("Верхняя строка:"), top_);
    bottom_ = new QSpinBox(this);
    bottom_->setRange(1, 1000000);
    bottom_->setValue(bottom + 1);
    fields->addRow(QStringLiteral("Нижняя строка:"), bottom_);
    left_ = new QSpinBox(this);
    left_->setRange(1, 1000000);
    left_->setValue(left + 1);
    fields->addRow(QStringLiteral("Левая колонка:"), left_);
    right_ = new QSpinBox(this);
    right_->setRange(1, 1000000);
    right_->setValue(right + 1);
    fields->addRow(QStringLiteral("Правая колонка:"), right_);

    // Поля, которых у вида области нет, выключены: значение из них не читается,
    // и правка в них всё равно ни на что не повлияла бы.
    const auto updateEnabled = [this] {
        const auto currentType =
            static_cast<v8::mxl::NamedArea::Type>(type_->currentData().toInt());
        const bool rectangle = currentType == v8::mxl::NamedArea::Type::Rectangle;
        const bool columns = rectangle || currentType == v8::mxl::NamedArea::Type::Columns;
        const bool rows = rectangle || currentType == v8::mxl::NamedArea::Type::Rows;
        left_->setEnabled(columns);
        right_->setEnabled(columns);
        top_->setEnabled(rows);
        bottom_->setEnabled(rows);
    };
    connect(type_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [updateEnabled](int) { updateEnabled(); });
    updateEnabled();

    layout->addLayout(fields);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

QString MxlAreaDialog::areaName() const {
    return name_->text().trimmed();
}

v8::mxl::NamedArea::Type MxlAreaDialog::type() const {
    return static_cast<v8::mxl::NamedArea::Type>(type_->currentData().toInt());
}

int MxlAreaDialog::top() const {
    // -1 — «граница не задана»: у области колонок строк нет (`hasRows()`).
    if (type() == v8::mxl::NamedArea::Type::Columns) {
        return -1;
    }
    return orderedRange(*top_, *bottom_).first;
}

int MxlAreaDialog::left() const {
    if (type() == v8::mxl::NamedArea::Type::Rows) {
        return -1;
    }
    return orderedRange(*left_, *right_).first;
}

int MxlAreaDialog::bottom() const {
    if (type() == v8::mxl::NamedArea::Type::Columns) {
        return -1;
    }
    return orderedRange(*top_, *bottom_).second;
}

int MxlAreaDialog::right() const {
    if (type() == v8::mxl::NamedArea::Type::Rows) {
        return -1;
    }
    return orderedRange(*left_, *right_).second;
}

MxlFillDialog::MxlFillDialog(v8::mxl::CellFill fill, const QString& text, const QString& details,
                             QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Заполнение ячейки"));
    setModal(true);
    setMinimumWidth(420);
    auto* layout = new QVBoxLayout(this);

    auto* kindGroup = new QGroupBox(QStringLiteral("Вид заполнения"), this);
    auto* kindLayout = new QHBoxLayout(kindGroup);
    text_ = new QRadioButton(QStringLiteral("Текст"), kindGroup);
    parameter_ = new QRadioButton(QStringLiteral("Параметр"), kindGroup);
    template_ = new QRadioButton(QStringLiteral("Шаблон"), kindGroup);
    kindLayout->addWidget(text_);
    kindLayout->addWidget(parameter_);
    kindLayout->addWidget(template_);
    kindLayout->addStretch(1);
    layout->addWidget(kindGroup);
    text_->setChecked(fill == v8::mxl::CellFill::Text);
    parameter_->setChecked(fill == v8::mxl::CellFill::Parameter);
    template_->setChecked(fill == v8::mxl::CellFill::Template);

    auto* fields = new QFormLayout();
    value_ = new QPlainTextEdit(this);
    value_->setPlainText(text);
    fields->addRow(QStringLiteral("Текст:"), value_);
    details_ = new QLineEdit(this);
    details_->setText(details);
    fields->addRow(QStringLiteral("Расшифровка:"), details_);
    layout->addLayout(fields);

    auto* parameterHint =
        v8::shell::hintLabel(QStringLiteral("Имя параметра макета, например СуммаБезНДС18"), this);
    parameterHint->setObjectName(QStringLiteral("fillHint"));
    parameterHint->setWordWrap(true);
    auto* templateHint = v8::shell::hintLabel(
        QStringLiteral("Текст с параметрами в квадратных скобках, например Итого: [Сумма]"), this);
    templateHint->setWordWrap(true);
    layout->addWidget(parameterHint);
    layout->addWidget(templateHint);

    // Подсказка показывается у того вида заполнения, к которому относится:
    // иначе она занимает место и путает при «Текст».
    const auto updateHints = [this, parameterHint, templateHint] {
        parameterHint->setVisible(parameter_->isChecked());
        templateHint->setVisible(template_->isChecked());
    };
    connect(parameter_, &QRadioButton::toggled, this, updateHints);
    connect(template_, &QRadioButton::toggled, this, updateHints);
    updateHints();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    // Проверка стоит на кнопке, а не в `QDialog::accept`: заголовок диалога не
    // объявляет свой `accept()`, а валидация нужна до закрытия окна.  Ошибка
    // показывается подсказкой, а не модальным окном.
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (parameter_->isChecked() && value_->toPlainText().trimmed().isEmpty()) {
            if (auto* hint = findChild<QLabel*>(QStringLiteral("fillHint"))) {
                hint->setText(QStringLiteral("Укажите имя параметра"));
            }
            return;
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

v8::mxl::CellFill MxlFillDialog::fill() const {
    if (parameter_->isChecked()) {
        return v8::mxl::CellFill::Parameter;
    }
    if (template_->isChecked()) {
        return v8::mxl::CellFill::Template;
    }
    return v8::mxl::CellFill::Text;
}

QString MxlFillDialog::text() const {
    return value_->toPlainText();
}

QString MxlFillDialog::details() const {
    return details_->text();
}

MxlDrawingDialog::MxlDrawingDialog(int top, int left, int bottom, int right, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Рисунок"));
    setModal(true);
    setMinimumWidth(380);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();

    kind_ = new QComboBox(this);
    kind_->addItem(QStringLiteral("Прямоугольник"),
                   static_cast<int>(v8::mxl::DrawingKind::Rectangle));
    kind_->addItem(QStringLiteral("Надпись"), static_cast<int>(v8::mxl::DrawingKind::Text));
    kind_->addItem(QStringLiteral("Линия"), static_cast<int>(v8::mxl::DrawingKind::Line));
    fields->addRow(QStringLiteral("Вид:"), kind_);

    top_ = new QSpinBox(this);
    top_->setRange(1, 1000000);
    top_->setValue(std::min(top, bottom) + 1);
    fields->addRow(QStringLiteral("Верхняя строка:"), top_);
    bottom_ = new QSpinBox(this);
    bottom_->setRange(1, 1000000);
    bottom_->setValue(std::max(top, bottom) + 1);
    fields->addRow(QStringLiteral("Нижняя строка:"), bottom_);
    left_ = new QSpinBox(this);
    left_->setRange(1, 1000000);
    left_->setValue(std::min(left, right) + 1);
    fields->addRow(QStringLiteral("Левая колонка:"), left_);
    right_ = new QSpinBox(this);
    right_->setRange(1, 1000000);
    right_->setValue(std::max(left, right) + 1);
    fields->addRow(QStringLiteral("Правая колонка:"), right_);

    text_ = new QPlainTextEdit(this);
    text_->setPlaceholderText(QStringLiteral("Текст надписи"));
    text_->setFixedHeight(72);
    fields->addRow(QStringLiteral("Текст:"), text_);

    autoSize_ = new QCheckBox(QStringLiteral("Растягивать по тексту"), this);
    fields->addRow(QString(), autoSize_);

    // Текст и авторасширение — свойства только надписи.
    const auto updateEnabled = [this] {
        const auto kind = static_cast<v8::mxl::DrawingKind>(kind_->currentData().toInt());
        const bool label = kind == v8::mxl::DrawingKind::Text;
        text_->setEnabled(label);
        autoSize_->setEnabled(label);
        if (label) {
            autoSize_->setChecked(true);
        }
    };
    connect(kind_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [updateEnabled](int) { updateEnabled(); });
    updateEnabled();

    layout->addLayout(fields);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (kind() == v8::mxl::DrawingKind::Text && text_->toPlainText().trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Рисунок"),
                                 QStringLiteral("У надписи должен быть текст."));
            return;
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

v8::mxl::DrawingKind MxlDrawingDialog::kind() const {
    return static_cast<v8::mxl::DrawingKind>(kind_->currentData().toInt());
}

int MxlDrawingDialog::top() const {
    return std::min(top_->value(), bottom_->value()) - 1;
}

int MxlDrawingDialog::bottom() const {
    return std::max(top_->value(), bottom_->value()) - 1;
}

int MxlDrawingDialog::left() const {
    return std::min(left_->value(), right_->value()) - 1;
}

int MxlDrawingDialog::right() const {
    return std::max(left_->value(), right_->value()) - 1;
}

QString MxlDrawingDialog::text() const {
    return text_->toPlainText();
}

bool MxlDrawingDialog::autoSize() const {
    return autoSize_->isChecked();
}

MxlPictureDialog::MxlPictureDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Картинка"));
    setModal(true);
    setMinimumWidth(430);
    auto* layout = new QVBoxLayout(this);

    auto* fileRow = new QHBoxLayout();
    path_ = new QLineEdit(this);
    path_->setReadOnly(true);
    path_->setPlaceholderText(QStringLiteral("Файл не выбран"));
    fileRow->addWidget(path_, 1);
    auto* choose = new QPushButton(QStringLiteral("Выбрать…"), this);
    fileRow->addWidget(choose);
    layout->addWidget(new QLabel(QStringLiteral("Изображение:"), this));
    layout->addLayout(fileRow);

    preview_ = new QLabel(this);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setMinimumHeight(120);
    preview_->setFrameShape(QFrame::StyledPanel);
    layout->addWidget(preview_);

    layout->addWidget(new QLabel(QStringLiteral("Вписать в рамку:"), this));
    stretch_ = new QRadioButton(QStringLiteral("Растянуть"), this);
    real_ = new QRadioButton(QStringLiteral("Реальный размер"), this);
    stretch_->setChecked(true);
    layout->addWidget(stretch_);
    layout->addWidget(real_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(choose, &QPushButton::clicked, this, [this] { chooseFile(); });
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (data().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Картинка"),
                                 QStringLiteral("Файл изображения не выбран или не читается."));
            return;
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    updatePreview();
}

void MxlPictureDialog::chooseFile() {
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Картинка"), QString(),
        QStringLiteral("Изображения (*.png *.jpg *.jpeg *.bmp *.gif *.svg);;Все файлы (*.*)"));
    if (file.isEmpty()) {
        return;
    }
    path_->setText(file);
    updatePreview();
}

void MxlPictureDialog::updatePreview() {
    const QByteArray bytes = data();
    if (bytes.isEmpty()) {
        preview_->setPixmap(QPixmap());
        preview_->setText(QStringLiteral("Предпросмотр"));
        return;
    }
    QPixmap picture;
    const QImage image = QImage::fromData(bytes);
    if (!image.isNull()) {
        picture = QPixmap::fromImage(image);
    }
    if (picture.isNull()) {
        preview_->setPixmap(QPixmap());
        preview_->setText(QStringLiteral("Предпросмотр недоступен: %1 байт").arg(bytes.size()));
        return;
    }
    preview_->setPixmap(picture.scaled(400, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

QString MxlPictureDialog::filePath() const {
    return path_->text();
}

QByteArray MxlPictureDialog::data() const {
    const QString file = path_->text();
    if (file.isEmpty()) {
        return QByteArray();
    }
    QFile stream(file);
    if (!stream.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return stream.readAll();
}

int MxlPictureDialog::pictureSize() const {
    return real_->isChecked() ? 0 : 1;
}

// ---- предпросмотр печати ---------------------------------------------------

namespace {

constexpr double kMmPerInch = 25.4;
constexpr double kPreviewDpi = 96.0;

/// Размер страницы в миллиметрах; `orientation` 2 — альбомная.
void pageSizeMm(const v8::mxl::PrintSettings& settings, double* width, double* height) {
    double w = 210.0;
    double h = 297.0; // A4 по умолчанию
    if (settings.pageWidthMm > 0 && settings.pageHeightMm > 0) {
        w = settings.pageWidthMm;
        h = settings.pageHeightMm;
    } else if (settings.pageSize == u"A3") {
        w = 297.0;
        h = 420.0;
    } else if (settings.pageSize == u"A5") {
        w = 148.0;
        h = 210.0;
    } else if (settings.pageSize == u"Letter") {
        w = 215.9;
        h = 279.4;
    }
    if (settings.valid && settings.orientation == 2) {
        std::swap(w, h);
    }
    *width = w;
    *height = h;
}

QString mmText(double value) {
    return QString::number(value, 'g', 4);
}

struct PreviewPage {
    int firstRow = 0;
    int lastRow = 0;
    int firstColumn = 0;
    int lastColumn = 0;
};

} // namespace

/// Полотно предпросмотра: раскладывает лист на страницы и рисует текущую тем
/// же раскладкой и рендерером, что редактор.
class MxlPrintPreviewDialog::Canvas final : public QWidget {
public:
    explicit Canvas(const v8::mxl::Document& document, QWidget* parent = nullptr)
        : QWidget(parent), document_(document) {
        layout_.setDocument(&document_);
        // Печать показывает все строки: сворачивание — свойство просмотра.
        layout_.setCollapseGroups(false);
        renderer_.setLayout(&layout_);
        buildPages();
    }

    int pageCount() const {
        return static_cast<int>(pages_.size());
    }
    int currentPage() const {
        return page_;
    }
    void setPage(int page) {
        const int clamped = std::clamp(page, 1, std::max(1, pageCount()));
        if (clamped == page_) {
            return;
        }
        page_ = clamped;
        update();
    }

    QString summary() const {
        double widthMm = 0.0;
        double heightMm = 0.0;
        pageSizeMm(document_.printSettings, &widthMm, &heightMm);
        return QStringLiteral("страница %1×%2 мм, масштаб %3%, страниц: %4")
            .arg(mmText(widthMm), mmText(heightMm))
            .arg(qRound(scale_ * 100.0))
            .arg(pageCount());
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(238, 238, 238));
        if (pageCount() == 0) {
            return;
        }
        // Страница целиком вписана в окно с полями.
        const double margin = 12.0;
        const double fit =
            std::min((width() - 2 * margin) / pageWidthPx_, (height() - 2 * margin) / pageHeightPx_);
        const double left = (width() - pageWidthPx_ * fit) / 2.0;
        const double top = (height() - pageHeightPx_ * fit) / 2.0;
        painter.save();
        painter.translate(left, top);
        painter.scale(fit, fit);
        painter.fillRect(QRectF(0, 0, pageWidthPx_, pageHeightPx_), Qt::white);
        painter.setPen(QPen(QColor(160, 160, 160), 1.0 / fit));
        painter.drawRect(QRectF(0, 0, pageWidthPx_, pageHeightPx_));

        const PreviewPage& page = pages_[static_cast<std::size_t>(page_ - 1)];
        const QRectF content(leftMarginPx_, topMarginPx_,
                             pageWidthPx_ - leftMarginPx_ - rightMarginPx_,
                             pageHeightPx_ - topMarginPx_ - bottomMarginPx_);
        painter.save();
        painter.setClipRect(content);
        painter.translate(content.left(), content.top());
        painter.scale(scale_, scale_);
        const double docLeft = layout_.columnLeft(page.firstColumn);
        const double docTop = layout_.rowTop(page.firstRow);
        painter.translate(-docLeft, -docTop);
        const QRectF visible(docLeft, docTop, content.width() / scale_,
                             content.height() / scale_);
        renderer_.draw(painter, visible, false, QString());
        painter.restore();

        // Границы полей — тонким пунктиром, как в 1С.
        painter.setPen(QPen(QColor(200, 200, 200), 1.0 / fit, Qt::DotLine));
        painter.drawRect(content);
        painter.restore();
    }

private:
    void buildPages() {
        double widthMm = 0.0;
        double heightMm = 0.0;
        pageSizeMm(document_.printSettings, &widthMm, &heightMm);
        pageWidthPx_ = widthMm / kMmPerInch * kPreviewDpi;
        pageHeightPx_ = heightMm / kMmPerInch * kPreviewDpi;

        const v8::mxl::PrintSettings& settings = document_.printSettings;
        const double marginMm = 10.0;
        topMarginPx_ = (settings.valid ? settings.topMarginMm : marginMm) / kMmPerInch * kPreviewDpi;
        bottomMarginPx_ =
            (settings.valid ? settings.bottomMarginMm : marginMm) / kMmPerInch * kPreviewDpi;
        leftMarginPx_ =
            (settings.valid ? settings.leftMarginMm : marginMm) / kMmPerInch * kPreviewDpi;
        rightMarginPx_ =
            (settings.valid ? settings.rightMarginMm : marginMm) / kMmPerInch * kPreviewDpi;
        scale_ = settings.valid ? std::clamp(settings.scale / 100.0, 0.1, 10.0) : 1.0;

        const double contentWidth = (pageWidthPx_ - leftMarginPx_ - rightMarginPx_) / scale_;
        const double contentHeight = (pageHeightPx_ - topMarginPx_ - bottomMarginPx_) / scale_;
        const int rows = std::max(1, document_.maxRowIndex() + 1);
        const int lastColumn = std::max(0, layout_.columnCount() - 1);

        // Страницы по строкам: разрыв начинает новую страницу, а строка, не
        // влезающая целиком, переносится на следующую.
        std::vector<std::pair<int, int>> rowPages;
        const auto hasRowBreak = [this](int row) {
            return std::any_of(document_.rowBreaks.begin(), document_.rowBreaks.end(),
                               [row](const v8::mxl::PageBreak& pageBreak) {
                                   return pageBreak.position == row;
                               });
        };
        int start = 0;
        while (start < rows) {
            double used = 0.0;
            int row = start;
            while (row < rows) {
                if (row > start && hasRowBreak(row)) {
                    break;
                }
                const double height = layout_.rowHeight(row);
                if (row > start && used + height > contentHeight) {
                    break;
                }
                used += height;
                ++row;
            }
            if (row == start) {
                ++row;
            }
            rowPages.emplace_back(start, row - 1);
            start = row;
        }

        // Страницы по колонкам: если ширина листа больше печатной, колонки
        // переносятся на следующую страницу.
        std::vector<std::pair<int, int>> columnPages;
        const auto hasColumnBreak = [this](int column) {
            return std::any_of(document_.columnBreaks.begin(), document_.columnBreaks.end(),
                               [column](const v8::mxl::PageBreak& pageBreak) {
                                   return pageBreak.position == column;
                               });
        };
        double sheetWidth = 0.0;
        for (int column = 0; column <= lastColumn; ++column) {
            sheetWidth += layout_.columnWidth(column);
        }
        if (sheetWidth <= contentWidth || lastColumn <= 0) {
            columnPages.emplace_back(0, lastColumn);
        } else {
            int column = 0;
            while (column <= lastColumn) {
                double used = 0.0;
                int end = column;
                while (end <= lastColumn) {
                    if (end > column && hasColumnBreak(end)) {
                        break;
                    }
                    const double width = layout_.columnWidth(end);
                    if (end > column && used + width > contentWidth) {
                        break;
                    }
                    used += width;
                    ++end;
                }
                if (end == column) {
                    ++end;
                }
                columnPages.emplace_back(column, end - 1);
                column = end;
            }
        }

        pages_.clear();
        for (const auto& rowPage : rowPages) {
            for (const auto& columnPage : columnPages) {
                PreviewPage page;
                page.firstRow = rowPage.first;
                page.lastRow = rowPage.second;
                page.firstColumn = columnPage.first;
                page.lastColumn = columnPage.second;
                pages_.push_back(page);
            }
        }
        if (pages_.empty()) {
            pages_.push_back(PreviewPage{});
        }
        page_ = std::clamp(page_, 1, pageCount());
    }

    const v8::mxl::Document& document_;
    MxlLayout layout_;
    MxlRenderer renderer_;
    std::vector<PreviewPage> pages_;
    int page_ = 1;
    double pageWidthPx_ = 0.0;
    double pageHeightPx_ = 0.0;
    double topMarginPx_ = 0.0;
    double bottomMarginPx_ = 0.0;
    double leftMarginPx_ = 0.0;
    double rightMarginPx_ = 0.0;
    double scale_ = 1.0;
};

MxlPrintPreviewDialog::MxlPrintPreviewDialog(const v8::mxl::Document& document, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Предпросмотр печати"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    canvas_ = new Canvas(document, this);
    canvas_->setObjectName(QStringLiteral("mxlPreviewCanvas"));
    canvas_->setMinimumSize(520, 640);
    layout->addWidget(canvas_, 1);

    auto* navigation = new QHBoxLayout();
    navigation->setSpacing(6);
    previous_ = new QPushButton(QStringLiteral("←"), this);
    previous_->setObjectName(QStringLiteral("mxlPreviewPrev"));
    next_ = new QPushButton(QStringLiteral("→"), this);
    next_->setObjectName(QStringLiteral("mxlPreviewNext"));
    caption_ = new QLabel(this);
    caption_->setObjectName(QStringLiteral("mxlPreviewCaption"));
    navigation->addWidget(previous_);
    navigation->addWidget(caption_);
    navigation->addWidget(next_);
    navigation->addStretch(1);
    auto* summary = new QLabel(canvas_->summary(), this);
    summary->setObjectName(QStringLiteral("mxlPreviewSummary"));
    navigation->addWidget(summary);
    auto* close = new QPushButton(QStringLiteral("Закрыть"), this);
    navigation->addWidget(close);
    layout->addLayout(navigation);

    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(previous_, &QPushButton::clicked, this, [this] { showPage(currentPage() - 1); });
    connect(next_, &QPushButton::clicked, this, [this] { showPage(currentPage() + 1); });
    resize(760, 900);
    showPage(1);
}

int MxlPrintPreviewDialog::pageCount() const {
    return canvas_->pageCount();
}

int MxlPrintPreviewDialog::currentPage() const {
    return canvas_->currentPage();
}

QString MxlPrintPreviewDialog::pageSummary() const {
    return canvas_->summary();
}

void MxlPrintPreviewDialog::showPage(int page) {
    canvas_->setPage(page);
    updateNavigation();
}

void MxlPrintPreviewDialog::updateNavigation() {
    const int total = std::max(1, pageCount());
    caption_->setText(QStringLiteral("Страница %1 из %2").arg(currentPage()).arg(total));
    previous_->setEnabled(currentPage() > 1);
    next_->setEnabled(currentPage() < total);
}

} // namespace v8::mxledit
