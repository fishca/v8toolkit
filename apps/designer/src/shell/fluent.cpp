#include "fluent.h"

#include "formui/form_theme.h"

#include <QApplication>
#include <QCoreApplication>
#include <QPalette>
#include <QSettings>
#include <QStyle>
#include <QStyleFactory>
#include <QWidget>

#ifdef V8_WITH_QLEMENTINE
#include <oclero/qlementine/style/QlementineStyle.hpp>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>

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

QColor rgb(std::uint32_t value) {
    return QColor(static_cast<int>((value >> 16) & 0xFFu), static_cast<int>((value >> 8) & 0xFFu),
                  static_cast<int>(value & 0xFFu));
}

QColor mix(const QColor& a, const QColor& b, qreal t) {
    const qreal k = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

qreal luminance(const QColor& color) {
    const auto channel = [](qreal value) {
        return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) +
           0.0722 * channel(color.blueF());
}

qreal contrast(const QColor& a, const QColor& b) {
    const qreal first = luminance(a);
    const qreal second = luminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

QColor bestTextOn(const QColor& background) {
    const QColor white(0xFF, 0xFF, 0xFF);
    const QColor black(0x00, 0x00, 0x00);
    return contrast(background, white) >= contrast(background, black) ? white : black;
}

#ifdef V8_WITH_QLEMENTINE
// Определены ниже, после activeStyleName(): токены собираются раньше, а
// активная тема Qlementine зависит от гаммы формы.
oclero::qlementine::Theme qlementineTheme();
bool qlementineStyleActive();
#endif

Tokens buildTokens() {
#ifdef V8_WITH_QLEMENTINE
    // В режиме Qlementine оболочка берёт цвета его темы: собственные панели
    // и стандартные контролы (диалоги, списки, чекбоксы) выглядят одним
    // продуктом, а не двумя разными стилями.
    if (qlementineStyleActive()) {
        const oclero::qlementine::Theme theme = qlementineTheme();
        const bool dark = v8::formui::appearance() == v8::formui::Appearance::Dark;
        const QColor base1 = theme.backgroundColorMain1;
        const QColor base2 = theme.backgroundColorMain2;
        // Светлая тема Qlementine: Main1 — белые панели, Main2 — серый фон.
        // Тёмная — наоборот: Main1 темнее, Main2 светлее.
        const QColor window = dark ? base1 : base2;
        const QColor layer = dark ? base2 : base1;
        const QColor text = theme.secondaryColor;
        const QColor accent = theme.primaryColor;
        return {
            .window = window,
            .layer = layer,
            .layerAlt = mix(layer, window, 0.55),
            .text = text,
            .secondary = mix(text, window, 0.22),
            .tertiary = mix(text, window, 0.45),
            .stroke = theme.borderColor,
            .controlStroke = theme.borderColor,
            .controlFill = layer,
            .controlHover = mix(layer, text, 0.06),
            .accent = accent,
            .accentHover = theme.primaryColorHovered,
            .accentPressed = theme.primaryColorPressed,
            .onAccent = theme.primaryColorForeground,
            .selection = mix(accent, layer, 0.86),
            .menuActive = mix(accent, layer, 0.72),
            .danger = theme.statusColorError,
            .success = theme.statusColorSuccess,
        };
    }
#endif
    const v8::formui::Palette& palette = v8::formui::activePalette();
    const QColor accent = palette.focus;
    const QColor white(0xFF, 0xFF, 0xFF);
    const QColor black(0x00, 0x00, 0x00);

    if (v8::formui::appearance() == v8::formui::Appearance::Dark) {
        const QColor darkAccent = mix(accent, white, 0.25);
        return {
            .window = rgb(0x202020),
            .layer = rgb(0x272727),
            .layerAlt = rgb(0x2D2D2D),
            .text = rgb(0xFFFFFF),
            .secondary = rgb(0xC7C7C7),
            .tertiary = rgb(0x9A9A9A),
            .stroke = rgb(0x3A3A3A),
            .controlStroke = rgb(0x4A4A4A),
            .controlFill = rgb(0x2D2D2D),
            .controlHover = rgb(0x383838),
            .accent = darkAccent,
            .accentHover = mix(darkAccent, white, 0.10),
            .accentPressed = mix(darkAccent, black, 0.10),
            .onAccent = bestTextOn(darkAccent),
            .selection = mix(darkAccent, rgb(0x272727), 0.82),
            .menuActive = mix(darkAccent, rgb(0x272727), 0.62),
            .danger = mix(palette.danger, white, 0.35),
            .success = mix(palette.success, white, 0.35),
        };
    }

    return {
        .window = rgb(0xF3F3F3),
        .layer = rgb(0xFFFFFF),
        .layerAlt = rgb(0xF9F9F9),
        .text = rgb(0x1A1A1A),
        .secondary = rgb(0x5C5C5C),
        // 12-px подписи должны проходить 4,5:1; #7A7A7A давал 3,87:1.
        .tertiary = rgb(0x6B6B6B),
        // Линии между областями (панели, закладки, сетка таблиц) остаются
        // тише рамок контролов, но и они должны быть видны на белом слое:
        // #E3E3E3 давал 1,28:1 и граница панели пропадала.
        .stroke = rgb(0xD1D1D1),
        // Рамки кнопок, полей и списков: #D6D6D6 давал 1,45:1 к белому и
        // контролы сливались с подложкой.  #A6A6A6 — 2,44:1, тот же вес,
        // что у рамки поля формы (fieldBorder светлой гаммы), так что
        // оболочка и контролы формы читаются одинаково.
        .controlStroke = rgb(0xA6A6A6),
        .controlFill = rgb(0xFFFFFF),
        .controlHover = rgb(0xF2F2F2),
        .accent = accent,
        .accentHover = mix(accent, black, 0.08),
        .accentPressed = mix(accent, black, 0.16),
        .onAccent = bestTextOn(accent),
        .selection = mix(accent, rgb(0xFFFFFF), 0.90),
        .menuActive = mix(accent, rgb(0xFFFFFF), 0.72),
        .danger = palette.danger,
        .success = palette.success,
    };
}

QPalette buildPalette(const Tokens& t) {
    QPalette palette;
    palette.setColor(QPalette::Window, t.window);
    palette.setColor(QPalette::WindowText, t.text);
    palette.setColor(QPalette::Base, t.layer);
    palette.setColor(QPalette::AlternateBase, t.layerAlt);
    palette.setColor(QPalette::Text, t.text);
    palette.setColor(QPalette::Button, t.layer);
    palette.setColor(QPalette::ButtonText, t.text);
    palette.setColor(QPalette::Highlight, t.accent);
    palette.setColor(QPalette::HighlightedText, t.onAccent);
    palette.setColor(QPalette::ToolTipBase, t.layer);
    palette.setColor(QPalette::ToolTipText, t.text);
    palette.setColor(QPalette::PlaceholderText, t.tertiary);
    palette.setColor(QPalette::Link, t.accent);
    palette.setColor(QPalette::Mid, t.stroke);
    palette.setColor(QPalette::Dark, t.controlStroke);
    palette.setColor(QPalette::Light, t.layer);
    palette.setColor(QPalette::Disabled, QPalette::Text, t.tertiary);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, t.tertiary);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, t.tertiary);
    palette.setColor(QPalette::Disabled, QPalette::Base, t.layerAlt);
    return palette;
}

} // namespace

namespace {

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

QFont font(int pixels, bool semibold) {
    QFont value;
    value.setFamilies({QStringLiteral("Segoe UI Variable Text"), QStringLiteral("Segoe UI"),
                       QStringLiteral("Noto Sans"), QStringLiteral("Arial")});
    value.setPixelSize(pixels);
    value.setWeight(semibold ? QFont::DemiBold : QFont::Normal);
    return value;
}

/// Подставляет роли палитры в QSS: `@text` → #rrggbb.
QString withTokens(QString sheet) {
    const Tokens& t = tokens();
    sheet.replace(QStringLiteral("@window"), t.window.name());
    sheet.replace(QStringLiteral("@layerAlt"), t.layerAlt.name());
    sheet.replace(QStringLiteral("@layer"), t.layer.name());
    sheet.replace(QStringLiteral("@text"), t.text.name());
    sheet.replace(QStringLiteral("@secondary"), t.secondary.name());
    sheet.replace(QStringLiteral("@tertiary"), t.tertiary.name());
    sheet.replace(QStringLiteral("@controlStroke"), t.controlStroke.name());
    sheet.replace(QStringLiteral("@controlFill"), t.controlFill.name());
    sheet.replace(QStringLiteral("@controlHover"), t.controlHover.name());
    sheet.replace(QStringLiteral("@accentPressed"), t.accentPressed.name());
    sheet.replace(QStringLiteral("@accentHover"), t.accentHover.name());
    sheet.replace(QStringLiteral("@onAccent"), t.onAccent.name());
    sheet.replace(QStringLiteral("@accent"), t.accent.name());
    sheet.replace(QStringLiteral("@selection"), t.selection.name());
    sheet.replace(QStringLiteral("@menuActive"), t.menuActive.name());
    sheet.replace(QStringLiteral("@stroke"), t.stroke.name());
    return sheet;
}

/// Минимальное оформление, которое остаётся в «нативном виде»: меню и
/// всплывающие списки.  Без него на тёмной палитре нативный стиль рисует
/// светлую подложку с белым текстом — пункты не видны.
QString popupStyleSheet() {
    return withTokens(QStringLiteral(R"(
QMenuBar#mainMenuBar { background: @window; padding: 0 6px; }
QMenuBar#mainMenuBar::item {
    background: transparent; color: @text; padding: 0 12px;
    border: 1px solid transparent; border-bottom: none;
}
QMenuBar#mainMenuBar::item:selected { background: @selection; }
QMenuBar#mainMenuBar[menuOpen="true"]::item:selected {
    background: @menuActive; border-color: @controlStroke;
}
QMenu { background: @layer; color: @text; border: 1px solid @stroke; padding: 4px; }
QMenu::item { padding: 5px 26px 5px 12px; }
QMenu::item:selected { background: @selection; color: @text; }
QMenu::item:disabled { color: @tertiary; }
QMenu::separator { height: 1px; background: @stroke; margin: 3px 8px; }
QComboBox QAbstractItemView {
    background: @layer; color: @text; border: 1px solid @stroke;
    selection-background-color: @selection; selection-color: @text; outline: 0;
}
QToolTip { background: @layer; color: @text; border: 1px solid @stroke; padding: 4px 8px; }
QMessageBox { background: @layer; }
QMessageBox QLabel { color: @text; }
)"));
}

QString styleSheet() {
    QString sheet = QStringLiteral(R"(
QMainWindow#mainWindow { background: @window; }
QWidget#contentRoot { background: @window; }
QWidget#pageHeader { background: @window; }
QWidget#commandBar { background: @window; }
QStackedWidget#commandBar { background: @window; }
QWidget#navPanel { background: @layer; border: none; border-radius: 6px; }
QWidget#formDesignerRoot { background: @window; }
QWidget#formDesignerLeft { background: @layer; border: 1px solid @stroke; border-radius: 8px; }
QScrollArea#formInspector { background: @layer; border: 1px solid @stroke; border-radius: 8px; }
QWidget#formInspectorContent { background: transparent; }
QScrollArea#formCanvasArea { background: @layerAlt; border: 1px solid @stroke; border-radius: 8px; }
QTreeWidget#formPalette, QTreeWidget#formElementTree {
    background: transparent; border: none; color: @text; outline: 0;
}
QTreeWidget#formPalette::item, QTreeWidget#formElementTree::item {
    padding: 4px 6px; border-radius: 4px;
}
QTreeWidget#formPalette::item:hover, QTreeWidget#formElementTree::item:hover {
    background: @controlHover;
}
QTreeWidget#formPalette::item:selected, QTreeWidget#formElementTree::item:selected {
    background: @selection; color: @text;
}
QTreeWidget#formElementTree QHeaderView::section {
    background: transparent; color: @tertiary; border: none;
    border-bottom: 1px solid @stroke; padding: 4px 6px; font-size: 12px;
}
QLabel#designerSection { font-size: 14px; font-weight: 600; color: @text; padding-top: 4px; }
QLabel#designerFieldLabel, QLabel#designerHint { font-size: 12px; color: @secondary; }
QFrame#designerSeparator { background: @stroke; border: none; max-height: 1px; }
QWidget#formInspector QLineEdit, QWidget#formInspector QComboBox {
    background: @controlFill; color: @text; border: 1px solid @controlStroke;
    border-radius: 4px; min-height: 26px; padding: 0 6px;
}
QWidget#formInspector QLineEdit:focus, QWidget#formInspector QComboBox:focus {
    border-color: @accent;
}
QWidget#formInspector QCheckBox { color: @text; spacing: 6px; }
QTableWidget#designerAttributes {
    background: @layer; alternate-background-color: @layerAlt; color: @text;
    border: 1px solid @stroke; gridline-color: @stroke; outline: 0;
    selection-background-color: @selection; selection-color: @text;
}
QTableWidget#designerAttributes QHeaderView::section {
    background: @layer; color: @secondary; border: none;
    border-bottom: 1px solid @stroke; padding: 4px 6px; font-size: 12px;
}
QPushButton#designerToolButton {
    background: @controlFill; color: @text; border: 1px solid @controlStroke;
    border-radius: 4px; padding: 0 10px; min-height: 26px;
}
QPushButton#designerToolButton:hover { background: @controlHover; }
QToolButton#designerTabClose {
    background: transparent; color: @secondary; border: none;
    border-radius: 3px; padding: 0 3px; margin-right: 2px;
}
QToolButton#designerTabClose:hover { background: @controlHover; color: @text; }
QToolBar#mainCommandBar {
    background: @layer; border: none; border-bottom: 1px solid @stroke;
    spacing: 4px; padding: 3px 8px;
}
QToolBar#mainCommandBar QPushButton {
    min-height: 22px; padding: 0 7px; font-size: 12px; border-radius: 4px;
}
QToolBar#mainCommandBar QPushButton#primaryButton {
    min-height: 22px; padding: 0 9px; font-size: 12px;
}
QToolBar#mainCommandBar QLabel#commandHint {
    color: @secondary; font-size: 12px; padding: 0 8px;
}
QToolBar#mainCommandBar QPushButton#themeButton {
    min-height: 22px; padding: 0 8px; font-size: 12px;
}
QLabel#pageTitle { font-size: 24px; font-weight: 600; color: @text; }
QLabel#pageSubtitle { font-size: 12px; color: @secondary; }
QLabel#navTitle { font-size: 14px; font-weight: 600; color: @text; }
QLabel#navHint { font-size: 12px; color: @tertiary; }
QLabel#statusTheme { font-size: 12px; color: @tertiary; padding-right: 10px; }
QLabel#commandHint { font-size: 12px; color: @tertiary; }
QLabel#contentHint { font-size: 12px; color: @secondary; }

QMenuBar#mainMenuBar { background: @window; padding: 0 6px; }
QMenuBar#mainMenuBar::item {
    background: transparent; color: @text; padding: 0 12px;
    border: 1px solid transparent; border-bottom: none;
}
QMenuBar#mainMenuBar::item:selected { background: @selection; }
QMenuBar#mainMenuBar[menuOpen="true"]::item:selected {
    background: @menuActive; border-color: @controlStroke;
}
QMenu { background: @layer; color: @text; border: 1px solid @stroke; padding: 4px; }
QMenu::item { padding: 5px 26px 5px 12px; }
QMenu::item:selected { background: @selection; color: @text; }
QMenu::item:disabled { color: @tertiary; }
QMenu::separator { height: 1px; background: @stroke; margin: 3px 8px; }

QPushButton#primaryButton {
    background: @accent; color: @onAccent; border: 1px solid @accent;
    border-radius: 4px; padding: 0 12px; min-height: 28px; font-weight: 600;
}
QPushButton#primaryButton:hover { background: @accentHover; border-color: @accentHover; }
QPushButton#primaryButton:pressed { background: @accentPressed; border-color: @accentPressed; }
QPushButton#primaryButton:disabled { background: @stroke; border-color: @stroke; color: @tertiary; }
QPushButton#secondaryButton, QPushButton#themeButton {
    background: @controlFill; color: @text; border: 1px solid @controlStroke;
    border-radius: 4px; padding: 0 10px; min-height: 28px;
}
QPushButton#secondaryButton:hover, QPushButton#themeButton:hover { background: @controlHover; }
QPushButton#secondaryButton:pressed, QPushButton#themeButton:pressed { background: @layerAlt; }
QPushButton#secondaryButton:disabled, QPushButton#themeButton:disabled {
    background: @controlFill; color: @tertiary; border-color: @stroke;
}

QLineEdit#treeFilter {
    background: @controlFill; color: @text; border: 1px solid @controlStroke;
    border-radius: 4px; min-height: 28px; padding: 0 8px;
    selection-background-color: @accent; selection-color: @onAccent;
}
QLineEdit#treeFilter:focus { border-color: @accent; }

QTreeWidget#metadataTree { background: transparent; border: none; color: @text; outline: 0; }
QTreeWidget#metadataTree::item { padding: 0px 6px; border-radius: 4px; }
QTreeWidget#metadataTree::item:hover { background: @controlHover; }
QTreeWidget#metadataTree::item:selected { background: @selection; color: @text; }
QTreeWidget#metadataTree::branch { background: transparent; }

QListWidget#objectSections { background: transparent; border: none; outline: 0; color: @text; }
QListWidget#objectSections::item { padding: 6px 10px; border-radius: 4px; }
QListWidget#objectSections::item:hover { background: @controlHover; }
QListWidget#objectSections::item:selected { background: @selection; color: @text; }

QMdiArea#documentArea {
    background: @window;
    border: none;
}
QMdiArea#documentArea > QWidget {
    background: @window;
}
QMdiSubWindow {
    background: @layer;
    border: 2px solid @accent;
}
QWidget#documentTitleBar {
    background: @accent;
}
QLabel#documentTitle {
    color: @onAccent;
    font-size: 12px;
    font-weight: 600;
    background: transparent;
}
QToolButton#documentTitleButton {
    background: transparent;
    color: @onAccent;
    border: none;
    border-radius: 3px;
    padding: 0;
    font-size: 13px;
}
QToolButton#documentTitleButton:hover {
    background: @accentHover;
}
QMdiSubWindow::title {
    background: @accent; color: @onAccent;
    padding: 3px 8px; font-weight: 600;
    border-bottom: 1px solid @accentPressed;
}
QMdiSubWindow::close-button, QMdiSubWindow::minimize-button,
QMdiSubWindow::maximize-button, QMdiSubWindow::restore-button {
    background: transparent; border: none; margin: 1px; padding: 2px;
}
QDockWidget {
    color: @text; font-weight: 600;
    border: 1px solid @accent;
}
QDockWidget::title {
    background: @accent; color: @onAccent; padding: 3px 8px;
    border: 1px solid @accent; border-bottom: 1px solid @accentPressed;
    border-top-left-radius: 4px; border-top-right-radius: 4px;
    font-size: 12px; font-weight: 600;
}
QDockWidget::close-button, QDockWidget::float-button {
    background: transparent; border: none; padding: 2px;
}
QDockWidget::close-button:hover, QDockWidget::float-button:hover {
    background: @accentHover; border-radius: 3px;
}
QDockWidget > QWidget { background: @window; border: 2px solid @accent; }
QWidget#mdiFrameOverlay { background: transparent; border: 2px solid @accent; }
QTabWidget#documentTabs::pane {
    border: 1px solid @stroke; border-radius: 6px; background: @layer; top: -1px;
}
QTabWidget#documentTabs QTabBar::tab {
    background: @layerAlt; color: @secondary; padding: 2px 10px; margin-right: 2px;
    font-size: 12px;
    border: 1px solid @controlStroke; border-bottom: none;
    border-top-left-radius: 6px; border-top-right-radius: 6px;
}
QTabWidget#documentTabs QTabBar::tab:hover { background: @controlHover; color: @text; }
QTabWidget#documentTabs QTabBar::tab:selected {
    background: @layer; color: @text; border-color: @accent;
    border-bottom: 1px solid @layer; font-weight: 600;
}
QTabWidget#objectInspectorTabs::pane, QTabWidget#formLeftTabs::pane {
    border: 1px solid @stroke; border-radius: 4px; background: @layer;
}
QTabWidget#objectInspectorTabs QTabBar::tab, QTabWidget#formLeftTabs QTabBar::tab {
    border: 1px solid @controlStroke; border-bottom: none; padding: 1px 7px;
    font-size: 11px;
    background: @layerAlt; color: @secondary;
}
QTabWidget#objectInspectorTabs QTabBar::tab:selected,
QTabWidget#formLeftTabs QTabBar::tab:selected {
    background: @accent; color: @onAccent; border-color: @accent; font-weight: 600;
}

QTableWidget#propertiesTable {
    background: @layer; alternate-background-color: @layerAlt; color: @text;
    border: none; gridline-color: @stroke; outline: 0;
    selection-background-color: @selection; selection-color: @text;
}
QTableWidget#propertiesTable::item { padding: 4px 8px; }
QTableWidget#propertiesTable QHeaderView::section {
    background: @layer; color: @secondary; border: none;
    border-bottom: 1px solid @stroke; padding: 6px 8px; font-size: 12px; font-weight: 600;
}

QPlainTextEdit#moduleEditor, QPlainTextEdit#outputView {
    background: @layer; color: @text; border: none; padding: 6px 8px;
    selection-background-color: @accent; selection-color: @onAccent;
}

QStatusBar#mainStatus { background: @window; border-top: 1px solid @stroke; color: @secondary; font-size: 12px; }
QStatusBar#mainStatus::item { border: none; }

QSplitter::handle { background: transparent; }
QSplitter::handle:hover { background: @stroke; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: @controlStroke; border-radius: 3px; min-height: 24px; }
QScrollBar::handle:vertical:hover { background: @tertiary; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: @controlStroke; border-radius: 3px; min-width: 24px; }
QScrollBar::handle:horizontal:hover { background: @tertiary; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }

QToolTip { background: @layer; color: @text; border: 1px solid @stroke; padding: 4px 8px; }

QMessageBox { background: @layer; }
QMessageBox QLabel { color: @text; }
QMessageBox QPushButton {
    background: @controlFill; color: @text; border: 1px solid @controlStroke;
    border-radius: 4px; padding: 0 12px; min-height: 30px;
}
QMessageBox QPushButton:hover { background: @controlHover; }
)");

    return withTokens(sheet);
}

namespace {

/// Стиль, с которым приложение стартовало: к нему возвращает «Системный».
QString platformStyleName() {
    static const QString name = [] {
        const QStyle* style = QApplication::style();
        return style != nullptr ? style->objectName().toLower() : QStringLiteral("fusion");
    }();
    return name;
}

/// Последний успешно применённый ключ стиля: objectName у QStyle заполнен не
/// всеми плагинами, а меню и диагностика должны показывать именно выбор.
QString& activeStyleName() {
    static QString name = platformStyleName();
    return name;
}

/// Режим без QSS; значение читает `apply()` и переключатель в меню.
bool& nativeView() {
    static bool enabled = false;
    return enabled;
}

/// Высота строки дерева; читается делегатом на каждый sizeHint.
int& treeRowHeightValue() {
    static int height = 26;
    return height;
}

#ifdef V8_WITH_QLEMENTINE
/// Тема Qlementine повторяет текущую палитру формы: гамма, светлая/тёмная
/// половина и акцент.  Так стандартные контролы и собственные контролы
/// конфигуратора выглядят одним продуктом.
oclero::qlementine::Theme qlementineTheme() {
    auto theme = v8::formui::appearance() == v8::formui::Appearance::Dark
                     ? oclero::qlementine::Theme::makeDark()
                     : oclero::qlementine::Theme::makeLight();
    return theme.withAccentColor(v8::formui::activePalette().focus);
}

/// Выбран ли Qlementine (не через QStyleFactory, поэтому отдельный ключ).
bool qlementineStyleActive() {
    return activeStyleName() == QStringLiteral("qlementine");
}

/// Созданный экземпляр стиля.  Держим указатель отдельно: после установки
/// глобальной QSS QApplication::style() возвращает QStyleSheetStyle, и
/// qobject_cast до Qlementine уже не достаёт, а тему обновлять нужно.
oclero::qlementine::QlementineStyle*& qlementineStylePtr() {
    static oclero::qlementine::QlementineStyle* style = nullptr;
    return style;
}
#endif

/// Сохранение выбранного стиля: пусто — системный, остальное — ключ стиля.
void storeInterfaceStyle(const QString& target) {
    const bool system = target.compare(platformStyleName(), Qt::CaseInsensitive) == 0;
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    stored.setValue(QStringLiteral("ui/style"), system ? QString() : target);
    stored.sync();
    if (stored.status() != QSettings::NoError) {
        QSettings portable(QCoreApplication::applicationDirPath() +
                               QStringLiteral("/v8designer.ini"),
                           QSettings::IniFormat);
        portable.setValue(QStringLiteral("ui/style"), target);
        portable.sync();
    }
}

}  // namespace

QStringList interfaceStyles() {
    QStringList styles = QStyleFactory::keys();
#ifdef V8_WITH_QLEMENTINE
    styles.append(QStringLiteral("qlementine"));
#endif
    return styles;
}

QString interfaceStyleLabel(const QString& id) {
    if (id == QStringLiteral("qlementine")) {
        return QStringLiteral("Qlementine");
    }
    if (id == QStringLiteral("windows11")) {
        return QStringLiteral("Windows 11");
    }
    if (id == QStringLiteral("windowsvista")) {
        return QStringLiteral("Windows Vista");
    }
    if (id == QStringLiteral("windows")) {
        return QStringLiteral("Windows (классический)");
    }
    if (id == QStringLiteral("fusion")) {
        return QStringLiteral("Fusion");
    }
    return id;
}

QString currentInterfaceStyle() {
    return activeStyleName();
}

QString platformInterfaceStyle() {
    return platformStyleName();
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
    if (persist) {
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
}

bool nativeViewEnabled() {
    return nativeView();
}

bool savedNativeView() {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    QString value = stored.value(QStringLiteral("ui/nativeView")).toString();
    if (value.isEmpty()) {
        QSettings portable(QCoreApplication::applicationDirPath() +
                               QStringLiteral("/v8designer.ini"),
                           QSettings::IniFormat);
        value = portable.value(QStringLiteral("ui/nativeView")).toString();
    }
    return value == QStringLiteral("1") || value.compare(QStringLiteral("true"),
                                                         Qt::CaseInsensitive) == 0;
}

void setNativeView(bool enabled, bool persist) {
    nativeView() = enabled;
    apply();
    if (persist) {
        QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                         QStringLiteral("v8designer"));
        stored.setValue(QStringLiteral("ui/nativeView"), enabled ? QStringLiteral("1")
                                                                : QString());
        stored.sync();
        if (stored.status() != QSettings::NoError) {
            QSettings portable(QCoreApplication::applicationDirPath() +
                                   QStringLiteral("/v8designer.ini"),
                               QSettings::IniFormat);
            portable.setValue(QStringLiteral("ui/nativeView"),
                              enabled ? QStringLiteral("1") : QString());
            portable.sync();
        }
    }
}

QString savedInterfaceStyle() {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    QString id = stored.value(QStringLiteral("ui/style")).toString();
    if (id.isEmpty()) {
        QSettings portable(QCoreApplication::applicationDirPath() +
                               QStringLiteral("/v8designer.ini"),
                           QSettings::IniFormat);
        id = portable.value(QStringLiteral("ui/style")).toString();
    }
    // Стиль мог исчезнуть из сборки (другая платформа Qt) — не ломаем запуск.
#ifdef V8_WITH_QLEMENTINE
    if (id.compare(QStringLiteral("qlementine"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("qlementine");
    }
#endif
    for (const QString& known : QStyleFactory::keys()) {
        if (known.compare(id, Qt::CaseInsensitive) == 0) {
            return known;
        }
    }
    return QString();
}

bool hasSavedInterfaceStyle() {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    if (stored.contains(QStringLiteral("ui/style"))) {
        return true;
    }
    QSettings portable(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/v8designer.ini"),
                       QSettings::IniFormat);
    return portable.contains(QStringLiteral("ui/style"));
}

QString defaultInterfaceStyle() {
#ifdef V8_WITH_QLEMENTINE
    return QStringLiteral("qlementine");
#else
    return QString();
#endif
}

void applyInterfaceStyle(const QString& id, bool persist) {
    QString target = id.isEmpty() ? platformStyleName() : id;
#ifdef V8_WITH_QLEMENTINE
    // Qlementine — единственный стиль, который создаёт не QStyleFactory:
    // плагин в поставку не входит, библиотека слинкована с конфигуратором.
    if (target.compare(QStringLiteral("qlementine"), Qt::CaseInsensitive) == 0) {
        auto* qlementine = new oclero::qlementine::QlementineStyle;
        qlementine->setTheme(qlementineTheme());
        QApplication::setStyle(qlementine);
        qlementineStylePtr() = qlementine;
        activeStyleName() = QStringLiteral("qlementine");
        apply();
        if (persist) {
            storeInterfaceStyle(QStringLiteral("qlementine"));
        }
        return;
    }
#endif
    // Ключи QStyleFactory регистрозависимы («Fusion», «windows11»), а CLI и
    // настройки хранят их в нижнем регистре: приводим к каноническому виду.
    for (const QString& known : QStyleFactory::keys()) {
        if (known.compare(target, Qt::CaseInsensitive) == 0) {
            target = known;
            break;
        }
    }
    QStyle* created = QStyleFactory::create(target);
    if (created == nullptr) {
        return;
    }
    QApplication::setStyle(created);
#ifdef V8_WITH_QLEMENTINE
    // Предыдущий Qlementine мог быть удалён QApplication::setStyle.
    qlementineStylePtr() = nullptr;
#endif
    activeStyleName() = target.toLower();
    // Смена стиля сбрасывает палитру и часть QSS-состояний: накладываем
    // оформление оболочки заново, иначе тёмная тема теряет цвета.
    apply();
    if (persist) {
        storeInterfaceStyle(target);
    }
}

void apply() {
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
#ifdef V8_WITH_QLEMENTINE
        // Тема Qlementine следует за гаммой и светлой/тёмной половиной формы:
        // переключение оформления обновляет и её, а не только палитру.
        if (qlementineStylePtr() != nullptr) {
            qlementineStylePtr()->setTheme(qlementineTheme());
        }
#endif
        refresh();
        // Шрифт ставится приложению, а не через QSS: иначе таблица стилей
        // перебила бы моноширинный шрифт редактора.
        app->setFont(font(14));
        app->setPalette(buildPalette(tokens()));
        // «Нативный вид»: QSS не ставим вовсе (пустая строка очищает прежнюю),
        // палитра остаётся, чтобы тёмная половина не превращалась в светлую.
        // Qlementine работает без глобальной QSS: QStyleSheetStyle оборачивает
        // его, а перерисовка через него при смене QSS/темы стабильно валит
        // приложение (реестр стиля в QMap, см. apps/designer/cmake).
        QString sheet;
#ifdef V8_WITH_QLEMENTINE
        if (qlementineStyleActive()) {
            sheet = QString();
        } else if (nativeView()) {
            sheet = popupStyleSheet();
        } else {
            sheet = styleSheet();
        }
#else
        sheet = nativeView() ? popupStyleSheet() : styleSheet();
#endif
        app->setStyleSheet(sheet);
    }
}

void applyWindowFrame(QWidget* window) {
#ifdef Q_OS_WIN
    if (window == nullptr) {
        return;
    }
    const HWND handle = reinterpret_cast<HWND>(window->winId());
    const BOOL dark = v8::formui::appearance() == v8::formui::Appearance::Dark ? TRUE : FALSE;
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

QString appearanceName() {
    return v8::formui::appearance() == v8::formui::Appearance::Dark ? QStringLiteral("Тёмная")
                                                                   : QStringLiteral("Светлая");
}

QString themeDescription() {
    return v8::formui::currentTheme().name + QStringLiteral(" · ") + appearanceName();
}

} // namespace v8::shell
