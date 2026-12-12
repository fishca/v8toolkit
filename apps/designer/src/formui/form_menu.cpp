// Выпадающее меню команд 1С: «Еще» панели и подменю стандартных групп.
//
// Метрики и цвета сняты со снимка меню «Еще» панели списка формы списка
// авансовых отчётов в окне клиента 8.3.27 при 100 % (ADR-0204, ADR-0212):
// панель 390×781 в рамке #A0A0A0, строки по 30 px, пиктограмма 16 px на 19 px
// от кромки, подпись с 46, сочетание клавиш серым справа за 31 px, треугольник
// подменю за 15 px, разделители групп #D9D5C2 с отступом 2 px сверху и 1 px
// снизу, строка под курсором залита #FACC1F.

#include "formui/form_menu.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QScreen>
#include <QStyleHints>

#include <algorithm>
#include <cmath>

#include "formui/form_icons.h"
#include "formui/form_style.h"

namespace v8::formui {
namespace {

/// Относительная яркость по WCAG — та же формула, что в `form_theme.cpp`.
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

/// Чернила строки под курсором: платформа рисует подпись тёмной на жёлтой
/// подсветке (#FACC1F), а в тёмной половине гаммы подсветка сама тёмная и
/// подпись светлеет — выбирается вариант с бо́льшим контрастом.
QColor inkOnHighlight() {
    const QColor white(0xFF, 0xFF, 0xFF);
    return contrast(style::menuHighlight(), white) >=
                   contrast(style::menuHighlight(), style::kText)
               ? white
               : style::kText;
}

} // namespace

std::vector<MenuItem> standardPanelMenuItems() {
    // Состав, порядок, разделители и сочетания клавиш — снимок меню «Еще»
    // панели списка в окне клиента 8.3.27 при 100 % (ADR-0204, ADR-0212).
    // Подпись поиска у платформы зависит от состояния: у клиента в снимке
    // стоит «Найти: Дата - 02.10.2025» — последний поиск с датой.  В превью
    // поиска нет, поэтому подпись без значения («Найти…»), как в списке команд
    // ADR-0204.  Пиктограммы платформы растром не хранятся: пункты без значка
    // палитры («Установить период…», «Отменить проведение», «Получить
    // ссылку…», «Выбрать настройки…») остаются с пустой колонкой значка.
    const auto item = [](const char* title, Glyph glyph, const char* shortcut = nullptr,
                         bool submenu = false, bool enabled = true,
                         bool separatorBefore = false) {
        MenuItem value;
        value.title = QString::fromUtf8(title);
        value.glyph = glyph;
        if (shortcut != nullptr) {
            value.shortcut = QString::fromUtf8(shortcut);
        }
        value.submenu = submenu;
        value.enabled = enabled;
        value.separatorBefore = separatorBefore;
        return value;
    };
    return {
        item("Создать", Glyph::Create, "Ins"),
        item("Скопировать", Glyph::Copy, "F9"),
        item("Изменить", Glyph::Change, "F2"),
        item("Пометить на удаление / Снять пометку", Glyph::Delete, "Del"),
        item("Обновить", Glyph::Refresh, "F5"),
        item("Установить период…", Glyph::None, nullptr, false, true, true),
        item("Провести", Glyph::Post, nullptr, false, true, true),
        item("Отменить проведение", Glyph::None),
        item("Найти…", Glyph::Search, "Ctrl+Alt+F", false, true, true),
        item("Расширенный поиск", Glyph::Filter, "Alt+F"),
        // «Отменить поиск» у клиента выключен, пока поиск не задан.
        item("Отменить поиск", Glyph::Search, "Ctrl+Q", false, false),
        item("Получить ссылку…", Glyph::None),
        item("Настроить список…", Glyph::List, nullptr, false, true, true),
        item("Выбрать настройки…", Glyph::None),
        item("Сохранить настройки…", Glyph::Save),
        item("Установить стандартные настройки", Glyph::None),
        item("Вывести список…", Glyph::List, nullptr, false, true, true),
        item("Создать на основании", Glyph::CreateBasedOn, nullptr, true),
        item("Дополнительные сведения", Glyph::AdditionalInfo, nullptr, false, true, true),
        item("ЭДО", Glyph::Edo, nullptr, true, true, true),
        item("Печать", Glyph::Print, nullptr, true),
        item("Отчеты", Glyph::List, nullptr, true),
        item("Органайзер", Glyph::Organizer, nullptr, true),
        item("Управление поиском", Glyph::Search, nullptr, true),
        item("Справка", Glyph::Help, "F1"),
    };
}

MenuPopup::MenuPopup(QWidget* parent) : QWidget(parent, Qt::Popup) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setFont(style::font());
}

void MenuPopup::setItems(std::vector<MenuItem> items) {
    items_ = std::move(items);
    focus_ = 0;
    for (std::size_t index = 0; index < items_.size(); ++index) {
        if (items_[index].enabled) {
            focus_ = int(index);
            break;
        }
    }
    updateGeometry();
    resize(sizeHint());
    update();
}

int MenuPopup::rowHeight() const {
    return style::kMenuRowHeight;
}

int MenuPopup::bodyOffset(int index) const {
    if (index < 0 || index >= int(items_.size())) {
        return style::kMenuPaddingTop;
    }
    int y = style::kMenuPaddingTop;
    for (int current = 0; current <= index; ++current) {
        if (items_[std::size_t(current)].separatorBefore) {
            y += style::kMenuSeparatorGapAbove + style::kMenuSeparatorGapBelow + 1;
        }
        if (current == index) {
            return y;
        }
        y += rowHeight();
    }
    return y;
}

QRect MenuPopup::itemRectInBody(int index) const {
    if (index < 0 || index >= int(items_.size())) {
        return QRect();
    }
    return QRect(0, bodyOffset(index), width(), rowHeight());
}

QRect MenuPopup::itemRect(int index) const {
    if (index < 0 || index >= int(items_.size())) {
        return QRect();
    }
    return itemRectInBody(index).translated(1, 1);
}

QRect MenuPopup::separatorRect(int index) const {
    if (index < 0 || index >= int(items_.size()) || !items_[std::size_t(index)].separatorBefore) {
        return QRect();
    }
    // В теле меню линия стоит за 2 px до строки пункта: 2 px отступа сверху,
    // линия, 1 px снизу.  Координаты тела сдвинуты на рамку меню (1 px).
    const int line = bodyOffset(index) - style::kMenuSeparatorGapBelow - 1;
    return QRect(style::kMenuSeparatorInset, line + 1, width() - 2 * style::kMenuSeparatorInset,
                 1);
}

bool MenuPopup::hasSubmenu() const {
    return std::any_of(items_.begin(), items_.end(),
                       [](const MenuItem& item) { return item.submenu; });
}

int MenuPopup::shortcutColumnWidth() const {
    const QFontMetrics metrics(font());
    int widest = 0;
    for (const MenuItem& item : items_) {
        widest = std::max(widest, metrics.horizontalAdvance(item.shortcut));
    }
    return widest;
}

QSize MenuPopup::sizeHint() const {
    const QFontMetrics metrics(font());
    int widestText = 0;
    for (const MenuItem& item : items_) {
        widestText = std::max(widestText, metrics.horizontalAdvance(item.title));
    }
    // Ширина — по самой длинной подписи плюс столбец сочетаний клавиш или
    // треугольников подменю.  Снимок меню «Еще»: подпись «Пометить на
    // удаление / Снять пометку» кончается на 275, «Ctrl+Alt+F» занимает
    // 300…359, меню — 390 px.
    int width = style::kMenuTextLeft + widestText + style::kMenuShortcutRight;
    if (const int shortcuts = shortcutColumnWidth(); shortcuts > 0) {
        width += style::kMenuShortcutGap + shortcuts;
    }
    if (hasSubmenu()) {
        width = std::max(width, style::kMenuTextLeft + widestText + 12 +
                                    style::kMenuArrowRight + style::kMenuArrowWidth);
    }
    int height = style::kMenuPaddingTop + style::kMenuPaddingBottom;
    for (const MenuItem& item : items_) {
        if (item.separatorBefore) {
            height += style::kMenuSeparatorGapAbove + style::kMenuSeparatorGapBelow + 1;
        }
        height += rowHeight();
    }
    // Рамка меню — 1 px по кругу (снимок: строка 0 и 780, столбцы 0 и 389).
    return QSize(std::max(width, 120) + 2, height + 2);
}

void MenuPopup::popupAt(QWidget* anchor) {
    if (anchor == nullptr) {
        return;
    }
    resize(sizeHint());
    const QPoint below = anchor->mapToGlobal(QPoint(0, anchor->height() + 2));
    const QPoint above = anchor->mapToGlobal(QPoint(0, -height() - 2));
    QPoint position = below;
    if (QScreen* screen = anchor->screen()) {
        const QRect available = screen->availableGeometry();
        if (position.y() + height() > available.bottom()) {
            position.setY(above.y());
        }
        if (position.y() < available.top()) {
            position.setY(available.top());
        }
        if (position.x() + width() > available.right()) {
            position.setX(available.right() - width());
        }
        if (position.x() < available.left()) {
            position.setX(available.left());
        }
    }
    move(position);
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
}

void MenuPopup::setFocusIndex(int index) {
    if (index < 0 || index >= int(items_.size())) {
        return;
    }
    if (!items_[std::size_t(index)].enabled) {
        return;
    }
    if (focus_ == index) {
        return;
    }
    focus_ = index;
    update();
}

void MenuPopup::updateFocus(int index) {
    setFocusIndex(index);
}

int MenuPopup::itemAt(const QPoint& position) const {
    for (int index = 0; index < int(items_.size()); ++index) {
        if (itemRect(index).contains(position)) {
            return index;
        }
    }
    return -1;
}

void MenuPopup::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), style::pageBackground());
    painter.setPen(style::menuBorder());
    painter.drawRect(0, 0, width() - 1, height() - 1);

    const QFontMetrics metrics(font());
    const int shortcutRight = width() - 1 - style::kMenuShortcutRight;
    for (int index = 0; index < int(items_.size()); ++index) {
        const MenuItem& item = items_[std::size_t(index)];
        const QRect rect = itemRect(index);
        if (!rect.isValid()) {
            continue;
        }
        if (const QRect separator = separatorRect(index); separator.isValid()) {
            painter.fillRect(separator, style::menuSeparator());
        }
        const bool highlighted = item.enabled && index == focus_;
        if (highlighted) {
            painter.fillRect(rect, style::menuHighlight());
        }
        const QColor ink = !item.enabled ? style::kDisabledText
                                         : (highlighted ? inkOnHighlight() : style::kText);
        if (item.glyph != Glyph::None) {
            const QRect iconRect(style::kMenuIconLeft, rect.top() + (rect.height() - style::kMenuIconSize) / 2,
                                 style::kMenuIconSize, style::kMenuIconSize);
            paintGlyph(painter, item.glyph, iconRect);
        }
        const int textTop = rect.top() + (rect.height() - metrics.height()) / 2;
        painter.setPen(ink);
        painter.setFont(font());
        if (item.submenu) {
            // Треугольник подменю стоит у правой кромки, поэтому подпись
            // обрезается раньше столбца сочетаний клавиш.
            const int textWidth = width() - style::kMenuArrowRight - style::kMenuArrowWidth - 6 -
                                  style::kMenuTextLeft;
            painter.drawText(QRect(style::kMenuTextLeft, textTop, textWidth, metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             metrics.elidedText(item.title, Qt::ElideRight, textWidth));
        } else {
            painter.drawText(QRect(style::kMenuTextLeft, textTop,
                                   shortcutRight - style::kMenuShortcutGap - style::kMenuTextLeft,
                                   metrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, item.title);
        }
        if (!item.shortcut.isEmpty()) {
            painter.setPen(highlighted ? ink : style::menuShortcut());
            const int shortcutWidth = metrics.horizontalAdvance(item.shortcut);
            painter.drawText(QRect(shortcutRight - shortcutWidth, textTop, shortcutWidth,
                                   metrics.height()),
                             Qt::AlignRight | Qt::AlignVCenter, item.shortcut);
        }
        if (item.submenu) {
            const int arrowX = width() - 1 - style::kMenuArrowRight - style::kMenuArrowWidth;
            const int arrowY = rect.top() + (rect.height() - style::kMenuArrowHeight) / 2;
            QPolygonF arrow;
            arrow << QPointF(arrowX, arrowY)
                  << QPointF(arrowX + style::kMenuArrowWidth, arrowY + style::kMenuArrowHeight / 2.0)
                  << QPointF(arrowX, arrowY + style::kMenuArrowHeight);
            painter.setBrush(ink);
            painter.setPen(Qt::NoPen);
            painter.drawPolygon(arrow);
            painter.setBrush(Qt::NoBrush);
        }
    }
}

void MenuPopup::mouseMoveEvent(QMouseEvent* event) {
    updateFocus(itemAt(event->position().toPoint()));
    QWidget::mouseMoveEvent(event);
}

void MenuPopup::mousePressEvent(QMouseEvent* event) {
    // Платформа закрывает меню по нажатию мимо и выбирает пункт по отпусканию:
    // так протяжка мышью оставляет меню открытым.
    if (itemAt(event->position().toPoint()) < 0) {
        close();
        return;
    }
    QWidget::mousePressEvent(event);
}

void MenuPopup::mouseReleaseEvent(QMouseEvent* event) {
    const int index = itemAt(event->position().toPoint());
    if (index >= 0 && items_[std::size_t(index)].enabled) {
        close();
        if (onTriggered) { onTriggered(index); }
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void MenuPopup::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
}

void MenuPopup::keyPressEvent(QKeyEvent* event) {
    const int count = int(items_.size());
    const auto step = [this, count](int from, int delta) {
        for (int index = from; index >= 0 && index < count; index += delta) {
            if (index == from) {
                continue;
            }
            if (items_[std::size_t(index)].enabled) {
                return index;
            }
        }
        return from;
    };
    switch (event->key()) {
    case Qt::Key_Escape:
        close();
        return;
    case Qt::Key_Up:
        setFocusIndex(step(focus_, -1));
        return;
    case Qt::Key_Down:
        setFocusIndex(step(focus_, 1));
        return;
    case Qt::Key_Home:
        for (int index = 0; index < count; ++index) {
            if (items_[std::size_t(index)].enabled) {
                setFocusIndex(index);
                break;
            }
        }
        return;
    case Qt::Key_End:
        for (int index = count - 1; index >= 0; --index) {
            if (items_[std::size_t(index)].enabled) {
                setFocusIndex(index);
                break;
            }
        }
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (focus_ >= 0 && focus_ < count && items_[std::size_t(focus_)].enabled) {
            const int index = focus_;
            close();
            if (onTriggered) { onTriggered(index); }
        }
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

} // namespace v8::formui
