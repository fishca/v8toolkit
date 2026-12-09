#include "theme.h"

#include <QApplication>
#include <QCoreApplication>
#include <QPalette>
#include <QSettings>
#include <QStyle>
#include <QStyleOption>
#include <QWidget>

#include "formui/form_theme.h"

#ifdef V8_WITH_QLEMENTINE
#include <oclero/qlementine/style/QlementineStyle.hpp>
#include <oclero/qlementine/style/Theme.hpp>
#endif

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
// NOMINMAX уже определено заголовками MinGW/Qt: повторное #define — предупреждение.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif

namespace v8::shell {

namespace {

QColor mix(const QColor& a, const QColor& b, qreal t) {
    const qreal k = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

bool darkAppearance() {
    return v8::formui::appearance() == v8::formui::Appearance::Dark;
}

#ifdef V8_WITH_QLEMENTINE

/// Qlementine на Qt 6.11 оставляла виджеты в ячейках деревьев и таблиц без
/// размера.  С 6.11 QStyledItemDelegate::updateEditorGeometry() вычисляет
/// рамку редактора через subElementRect(SE_ItemViewItemText), а Qlementine
/// возвращает для такой ячейки пустую рамку, если в ней нет текста — ровно
/// так выглядит ячейка под QTreeWidget::setItemWidget() и
/// QTableWidget::setCellWidget().  В инспекторе свойств от этого пропадали
/// значения (QLineEdit, QCheckBox и QComboBox шириной 0), в диалогах
/// регистров — колонка вида поля.
///
/// Ячейке без текста рисовать нечего, поэтому её полная рамка — верное место
/// для редактора; делегат до 6.11 делал именно так.  На старых Qt правка
/// ничего не меняет: тот же subElementRect там используется только для
/// отрисовки, а пустой текст не рисуется.
class V8QlementineStyle : public oclero::qlementine::QlementineStyle {
public:
    explicit V8QlementineStyle(QObject* parent = nullptr)
        : oclero::qlementine::QlementineStyle(parent) {}

    QRect subElementRect(SubElement element, const QStyleOption* option,
                         const QWidget* widget) const override {
        const QRect rect = oclero::qlementine::QlementineStyle::subElementRect(
            element, option, widget);
        if (element == SE_ItemViewItemText && rect.isNull() && option != nullptr) {
            return option->rect;
        }
        return rect;
    }
};

oclero::qlementine::Theme makeQlementineTheme() {
    auto theme = darkAppearance() ? oclero::qlementine::Theme::makeDark()
                                  : oclero::qlementine::Theme::makeLight();
    // Акцент, метрики и нейтральные слои — фирменные цвета Qlementine: оболочка
    // и стандартные контролы выглядят одним стилем, а гамма формы остаётся
    // оформлением самих форм.
    // Конфигуратор — плотный рабочий инструмент: отступы Qlementine по
    // умолчанию просторнее, чем у 1С, и командная панель не влезает в 1280 px.
    theme.spacing = 6;
    return theme;
}

/// Тема, которой живёт приложение.  Хранится отдельно от QStyle: указатель на
/// стиль может смениться, а токены оболочке нужны всегда.
oclero::qlementine::Theme& qlementineTheme() {
    static oclero::qlementine::Theme theme = makeQlementineTheme();
    return theme;
}

oclero::qlementine::QlementineStyle* qlementineStyle() {
    return qobject_cast<oclero::qlementine::QlementineStyle*>(QApplication::style());
}

#else

[[maybe_unused]] bool qlementineBuilt() {
    return false;
}

#endif

Tokens buildTokens() {
#ifdef V8_WITH_QLEMENTINE
    const oclero::qlementine::Theme& theme = qlementineTheme();
    const bool dark = darkAppearance();
    const QColor window = theme.backgroundColorMain2;
    const QColor layer = theme.backgroundColorMain1;
    const QColor text = theme.secondaryColor;
    return {
        .window = window,
        .layer = layer,
        .layerAlt = theme.backgroundColorMain3,
        .text = text,
        .secondary = mix(text, layer, 0.22),
        .tertiary = mix(text, layer, 0.45),
        .stroke = theme.borderColor,
        .controlStroke = theme.borderColor,
        .controlFill = theme.neutralColor,
        .controlHover = theme.neutralColorHovered,
        .accent = theme.primaryColor,
        .accentHover = theme.primaryColorHovered,
        .accentPressed = theme.primaryColorPressed,
        .onAccent = theme.primaryColorForeground,
        .selection = mix(theme.primaryColor, layer, dark ? 0.72 : 0.86),
        .menuActive = mix(theme.primaryColor, layer, dark ? 0.55 : 0.72),
        .danger = theme.statusColorError,
        .success = theme.statusColorSuccess,
    };
#else
    // Сборка без Qlementine: прежние нейтральные палитры оболочки, чтобы
    // приложение оставалось читаемым на любом системном стиле.
    const v8::formui::Palette& palette = v8::formui::activePalette();
    const QColor accent = palette.focus;
    if (darkAppearance()) {
        return {
            .window = QColor(0x20, 0x20, 0x20),
            .layer = QColor(0x27, 0x27, 0x27),
            .layerAlt = QColor(0x2D, 0x2D, 0x2D),
            .text = QColor(0xFF, 0xFF, 0xFF),
            .secondary = QColor(0xC7, 0xC7, 0xC7),
            .tertiary = QColor(0x9A, 0x9A, 0x9A),
            .stroke = QColor(0x3A, 0x3A, 0x3A),
            .controlStroke = QColor(0x4A, 0x4A, 0x4A),
            .controlFill = QColor(0x2D, 0x2D, 0x2D),
            .controlHover = QColor(0x38, 0x38, 0x38),
            .accent = mix(accent, QColor(0xFF, 0xFF, 0xFF), 0.25),
            .accentHover = mix(accent, QColor(0xFF, 0xFF, 0xFF), 0.35),
            .accentPressed = mix(accent, QColor(0x00, 0x00, 0x00), 0.10),
            .onAccent = QColor(0xFF, 0xFF, 0xFF),
            .selection = mix(accent, QColor(0x27, 0x27, 0x27), 0.82),
            .menuActive = mix(accent, QColor(0x27, 0x27, 0x27), 0.62),
            .danger = mix(palette.danger, QColor(0xFF, 0xFF, 0xFF), 0.35),
            .success = mix(palette.success, QColor(0xFF, 0xFF, 0xFF), 0.35),
        };
    }
    return {
        .window = QColor(0xF3, 0xF3, 0xF3),
        .layer = QColor(0xFF, 0xFF, 0xFF),
        .layerAlt = QColor(0xE3, 0xE3, 0xE3),
        .text = QColor(0x1A, 0x1A, 0x1A),
        .secondary = QColor(0x5C, 0x5C, 0x5C),
        .tertiary = QColor(0x6B, 0x6B, 0x6B),
        .stroke = QColor(0xD1, 0xD1, 0xD1),
        .controlStroke = QColor(0xA6, 0xA6, 0xA6),
        .controlFill = QColor(0xFF, 0xFF, 0xFF),
        .controlHover = QColor(0xF2, 0xF2, 0xF2),
        .accent = accent,
        .accentHover = mix(accent, QColor(0x00, 0x00, 0x00), 0.08),
        .accentPressed = mix(accent, QColor(0x00, 0x00, 0x00), 0.16),
        .onAccent = QColor(0xFF, 0xFF, 0xFF),
        .selection = mix(accent, QColor(0xFF, 0xFF, 0xFF), 0.90),
        .menuActive = mix(accent, QColor(0xFF, 0xFF, 0xFF), 0.72),
        .danger = palette.danger,
        .success = palette.success,
    };
#endif
}

Tokens& mutableTokens() {
    static Tokens value = buildTokens();
    return value;
}

} // namespace

const Tokens& tokens() {
    return mutableTokens();
}

void refresh() {
    mutableTokens() = buildTokens();
}

int borderRadius() {
#ifdef V8_WITH_QLEMENTINE
    return static_cast<int>(std::lround(qlementineTheme().borderRadius));
#else
    return 6;
#endif
}

int spacing() {
#ifdef V8_WITH_QLEMENTINE
    return qlementineTheme().spacing;
#else
    return 8;
#endif
}

int controlHeight() {
#ifdef V8_WITH_QLEMENTINE
    return qlementineTheme().controlHeightLarge;
#else
    return 28;
#endif
}

int titleBarHeight() {
#ifdef V8_WITH_QLEMENTINE
    return qlementineTheme().titleBarHeight;
#else
    return 32;
#endif
}

QFont font(int pixels, bool semibold) {
#ifdef V8_WITH_QLEMENTINE
    QFont value = semibold ? qlementineTheme().fontBold : qlementineTheme().fontRegular;
#else
    QFont value(QStringLiteral("Segoe UI"));
    value.setWeight(semibold ? QFont::DemiBold : QFont::Normal);
#endif
    if (pixels > 0) {
        value.setPixelSize(pixels);
    }
    return value;
}

void apply() {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (app == nullptr) {
        return;
    }
#ifdef V8_WITH_QLEMENTINE
    qlementineTheme() = makeQlementineTheme();
    auto* style = qlementineStyle();
    if (style == nullptr) {
        // Стиль создаётся один раз: QApplication забирает его во владение, а
        // смена темы дальше только перекрашивает виджеты.
        style = new V8QlementineStyle(app);
        style->setAnimationsEnabled(true);
        style->setToolTipMatchesTheme(true);
        app->setStyle(style);
    }
    style->setTheme(qlementineTheme());
    // Таблицу стилей никогда не ставим: QStyleSheetStyle поверх Qlementine
    // ломает реестр стиля (ADR-0124).  Пустая строка дополнительно снимает
    // QSS, если она пришла из чужого кода.
    app->setStyleSheet(QString());
    app->setPalette(qlementineTheme().palette);
    app->setFont(qlementineTheme().fontRegular);
#endif
    refresh();
}

QString appearanceName() {
    return darkAppearance() ? QStringLiteral("Тёмная") : QStringLiteral("Светлая");
}

QString themeDescription() {
    return v8::formui::currentTheme().name + QStringLiteral(" · ") + appearanceName();
}

QString currentInterfaceStyle() {
#ifdef V8_WITH_QLEMENTINE
    if (qlementineStyle() != nullptr) {
        return QStringLiteral("qlementine");
    }
#endif
    const QStyle* style = QApplication::style();
    return style != nullptr ? style->objectName().toLower() : QString();
}

int& treeRowHeightValue() {
    static int height = 26;
    return height;
}

int treeRowHeight() {
    return treeRowHeightValue();
}

int savedTreeRowHeight() {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    int value = 26;
    if (stored.contains(QStringLiteral("ui/treeRowHeight"))) {
        value = stored.value(QStringLiteral("ui/treeRowHeight"), 26).toInt();
    } else {
        QSettings portable(QCoreApplication::applicationDirPath() +
                               QStringLiteral("/v8designer.ini"),
                           QSettings::IniFormat);
        value = portable.value(QStringLiteral("ui/treeRowHeight"), 26).toInt();
    }
    return value < 18 ? 18 : (value > 44 ? 44 : value);
}

void setTreeRowHeight(int pixels, bool persist) {
    treeRowHeightValue() = pixels < 18 ? 18 : (pixels > 44 ? 44 : pixels);
    if (!persist) {
        return;
    }
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    stored.setValue(QStringLiteral("ui/treeRowHeight"), treeRowHeightValue());
    stored.sync();
    if (stored.status() != QSettings::NoError) {
        QSettings portable(QCoreApplication::applicationDirPath() +
                               QStringLiteral("/v8designer.ini"),
                           QSettings::IniFormat);
        portable.setValue(QStringLiteral("ui/treeRowHeight"), treeRowHeightValue());
        portable.sync();
    }
}

void applyWindowFrame(QWidget* window) {
#ifdef Q_OS_WIN
    if (window == nullptr) {
        return;
    }
    const HWND handle = reinterpret_cast<HWND>(window->winId());
    const BOOL dark = darkAppearance() ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20; в сборках до 20H1 атрибут был 19.
    if (FAILED(DwmSetWindowAttribute(handle, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(handle, 19, &dark, sizeof(dark));
    }
    SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
#else
    Q_UNUSED(window);
#endif
}

} // namespace v8::shell
