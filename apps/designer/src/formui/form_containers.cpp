#include "form_containers.h"

#include "form_buttons.h"
#include "form_style.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QRegion>
#include <QVBoxLayout>

#include <algorithm>

namespace v8::formui {

namespace {

/// Разделитель между группами кнопок командной панели.
class CommandBarSeparator final : public QWidget {
public:
    explicit CommandBarSeparator(QWidget* parent) : QWidget(parent) {
        setFixedWidth(9);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setPen(style::kBorder);
        painter.drawLine(width() / 2, 4, width() / 2, height() - 4);
    }
};

} // namespace

Group::Group(const QString& title, QWidget* parent) : QWidget(parent), title_(title) {
    setFont(style::font(style::kFontPixels, true));
    outer_ = new QVBoxLayout(this);
    outer_->setSpacing(0);

    content_ = new QWidget(this);
    body_ = new QVBoxLayout(content_);
    body_->setContentsMargins(0, 0, 0, 0);
    body_->setSpacing(6);
    outer_->addWidget(content_);

    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    updateMargins();
}

bool Group::hasTitle() const {
    return titleVisible_ && !title_.isEmpty();
}

void Group::setFrameVisible(bool visible) {
    frameVisible_ = visible;
    updateMargins();
}

void Group::setTitleVisible(bool visible) {
    titleVisible_ = visible;
    updateMargins();
}

void Group::setCollapsible(bool collapsible) {
    collapsible_ = collapsible;
    updateMargins();
}

void Group::setCollapsed(bool collapsed) {
    collapsed_ = collapsed;
    updateMargins();
}

void Group::setBackground(const QColor& color) {
    background_ = color;
    // Панель с фоном в 1С занимает ширину своего содержимого, а не всего
    // контейнера: серая полоса итогов «Авансового отчёта» — 704 px при
    // странице 948 (ADR-0138).  Политика Preferred оставляет ширину за
    // раскладкой — текст панели задаёт её size hint, а положение (слева,
    // если ширины нет) выставляет вертикальный контейнер формы.
    if (color.isValid()) {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    }
    update();
}

void Group::updateMargins() {
    const bool title = hasTitle();
    if (collapsed_) {
        content_->setVisible(false);
        outer_->setContentsMargins(0, 24, 0, 0);
        setMaximumHeight(24);
    } else {
        content_->setVisible(true);
        setMaximumHeight(QWIDGETSIZE_MAX);
        if (frameVisible_) {
            outer_->setContentsMargins(11, title ? 25 : 11, 11, 11);
        } else {
            outer_->setContentsMargins(0, title ? 23 : 0, 0, 0);
        }
    }
    updateGeometry();
    update();
}

void Group::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setFont(font());

    // Фон панели итогов 1С: сплошная заливка без рамки, поля внутри остаются
    // белыми.  Цвет берётся из палитры формы, а не из выгрузки 1С.
    if (background_.isValid() && !collapsed_) {
        painter.fillRect(rect(), background_);
    }

    const QFontMetrics metrics(font());
    const int titleWidth = hasTitle() ? metrics.horizontalAdvance(title_) : 0;
    const int titleX = collapsible_ ? 22 : 10;

    if (frameVisible_ && !collapsed_) {
        // Рамку группы 1С разрывает под заголовком.  Вместо заливки под
        // заголовком фоном формы (он серый, а группа стоит на белой странице)
        // рамка рисуется с вырезом: цвет поверхности под группой любой.
        const QRectF frame(0.5, 10.5, width() - 1.0, height() - 11.0);
        if (hasTitle()) {
            const QRectF cut(titleX - 3.0, 2.0, titleWidth + 7.0, 17.0);
            painter.save();
            painter.setClipRegion(
                QRegion(rect()).subtracted(QRegion(cut.toAlignedRect())));
            painter.setPen(style::kBorderStrong);
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(frame, 4, 4);
            painter.restore();
        } else {
            painter.setPen(style::kBorderStrong);
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(frame, 4, 4);
        }
    }

    if (!hasTitle()) {
        return;
    }

    painter.setPen(style::kHeading);
    painter.drawText(QRectF(titleX, 0, width() - titleX - 8, 21), Qt::AlignLeft | Qt::AlignVCenter,
                     title_);

    if (collapsible_) {
        QPolygonF triangle;
        if (collapsed_) {
            triangle << QPointF(10, 6) << QPointF(10, 14) << QPointF(16, 10);
        } else {
            triangle << QPointF(10, 8) << QPointF(18, 8) << QPointF(14, 13);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kMuted);
        painter.drawPolygon(triangle);
    }
}

void Group::mouseReleaseEvent(QMouseEvent* event) {
    if (collapsible_ && event->button() == Qt::LeftButton && event->position().y() <= 23.0) {
        setCollapsed(!collapsed_);
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

CommandBar::CommandBar(QWidget* parent) : QWidget(parent) {
    setFixedHeight(style::kCommandBarHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFont(style::font());
    layout_ = new QHBoxLayout(this);
    // Панель команд самой формы идёт вплотную к кромке листа: у клиента 8.3.27
    // кнопка по умолчанию занимает 224…385 при листе с 224, а «?» кончается на
    // 960 при кромке 960 (ADR-0163).  Панель таблицы стоит внутри страницы и
    // получает поле 3 px от `FormView`.
    layout_->setContentsMargins(0, 1, 0, 1);
    // Зазор между кнопками — 9 px, как у платформы: в окне 8.3.27 при 100 %
    // «Добавить» занимает 238…315, «Добавить билет» — 331…445 (между рамками
    // 9 px), а между группами команд — 20 px (ADR-0150).
    layout_->setSpacing(9);
}

void CommandBar::addButton(Button* button, bool flat) {
    if (flat) {
        button->setKind(Button::Kind::Flat);
    }
    // Команды — только левая часть панели; всё, что стоит после растяжения
    // («Еще», «?», лупа поиска), в «Еще» не уносится: это хвост платформенной
    // панели (ADR-0150).
    if (!tail_) {
        commands_.push_back(button);
    }
    layout_->addWidget(button);
}

void CommandBar::addSeparator() {
    layout_->addWidget(new CommandBarSeparator(this));
}

void CommandBar::addStretch() {
    tail_ = true;
    layout_->addStretch(1);
}

void CommandBar::addWidget(QWidget* widget) {
    // Виджет до растяжения — такая же команда панели: компактная группа
    // стрелок «Переместить вверх/вниз» уходит в «Еще» вместе с кнопками.
    if (!tail_) {
        commands_.push_back(widget);
    }
    layout_->addWidget(widget);
}

void CommandBar::addSpacing(int pixels) {
    layout_->addSpacing(pixels);
}

void CommandBar::setContentMargins(int left, int top, int right, int bottom) {
    layout_->setContentsMargins(left, top, right, bottom);
    layout_->invalidate();
    updateGeometry();
}

void CommandBar::setOverflowButton(Button* button) {
    overflow_ = button;
    updateOverflow();
}

void CommandBar::setCommandVisible(QWidget* widget, bool visible) {
    if (widget != nullptr) {
        widget->setVisible(visible);
    }
}

bool CommandBar::commandVisible(QWidget* widget) const {
    return widget != nullptr && !widget->isHidden();
}

QStringList CommandBar::overflowTitles() const {
    QStringList titles;
    for (const OverflowCommand& command : overflowCommands()) {
        titles << command.title;
    }
    return titles;
}

std::vector<OverflowCommand> CommandBar::overflowCommands() const {
    // Меню «Еще» строится по тем же командам, которые спрятаны: подпись —
    // текст кнопки, у пиктограммной кнопки её даёт подсказка (у компактной
    // группы стрелок «Переместить вверх/вниз» подписи живут только в
    // подсказках), а рисунок платформа берёт из пиктограммы команды
    // (ADR-0150, ADR-0212).
    const auto append = [](std::vector<OverflowCommand>& result, const Button* button) {
        OverflowCommand command;
        command.title = button->text().isEmpty() ? button->toolTip() : button->text();
        command.tooltip = button->toolTip();
        command.glyph = button->glyph();
        result.push_back(command);
    };
    std::vector<OverflowCommand> result;
    for (QWidget* widget : commands_) {
        if (commandVisible(widget)) {
            continue;
        }
        if (auto* button = dynamic_cast<Button*>(widget)) {
            append(result, button);
            continue;
        }
        // Компактная группа: подписи её кнопок — в подсказках.
        for (QObject* child : widget->children()) {
            if (auto* nested = dynamic_cast<Button*>(child)) {
                append(result, nested);
            }
        }
    }
    return result;
}

QSize CommandBar::minimumSizeHint() const {
    if (layout_ == nullptr || overflow_ == nullptr) {
        // Кнопки прятать некуда: панель без «Еще» требует ширину под все
        // команды (так её показывает галерея контролов).
        return QWidget::minimumSizeHint();
    }
    // Командная панель не задаёт ширину формы: у платформы команды, которым не
    // хватило места, уходят в «Еще», а окно шире панели не становится.  В
    // минимуме остаются первая команда и хвост («Еще», «?», дополнения
    // таблицы), остальные кнопки скрыты (ADR-0150).
    int width = 0;
    int items = 0;
    for (int index = 0; index < layout_->count(); ++index) {
        QLayoutItem* item = layout_->itemAt(index);
        if (QWidget* widget = item->widget()) {
            const bool command = std::find(commands_.begin(), commands_.end(), widget) !=
                                 commands_.end();
            if (command && !commands_.empty() && widget != commands_.front()) {
                continue;
            }
            width += widget->minimumWidth() > 0 ? widget->minimumWidth()
                                                : widget->sizeHint().width();
        } else {
            width += item->minimumSize().width();
        }
        ++items;
    }
    if (items > 1) {
        width += layout_->spacing() * (items - 1);
    }
    return QSize(width, QWidget::minimumSizeHint().height());
}

void CommandBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateOverflow();
}

void CommandBar::updateOverflow() {
    if (commands_.empty()) {
        return;
    }
    for (QWidget* widget : commands_) {
        setCommandVisible(widget, true);
    }
    if (overflow_ == nullptr || layout_ == nullptr) {
        return;
    }
    // Прячем последние команды, пока панель не помещается: 1С уносит в «Еще»
    // хвост списка, а первую команду («Провести и закрыть», «Добавить»)
    // оставляет всегда.
    while (layout_->sizeHint().width() > width()) {
        QWidget* last = nullptr;
        for (QWidget* widget : commands_) {
            if (commandVisible(widget)) {
                last = widget;
            }
        }
        if (last == nullptr || last == commands_.front()) {
            break;
        }
        setCommandVisible(last, false);
    }
}

void CommandBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    // Панель команд — белая полоса листа, как у платформы: у окна 1С 8.3.27
    // она закрашена #FFFFFF от края до края и ограничена снизу линией, а
    // фон формы вокруг остаётся #F3F3F3 (ADR-0145).
    painter.fillRect(rect(), style::pageBackground());
    painter.setPen(style::kBorder);
    painter.drawLine(0, height() - 1, width(), height() - 1);
}

TabBar::TabBar(QWidget* parent) : QTabBar(parent) {
    setFont(style::font(style::kTabFontPixels));
    setExpanding(false);
    setDrawBase(false);
    setUsesScrollButtons(false);
    setElideMode(Qt::ElideRight);
    // Подсветка наведения: у неактивной закладки подпись без неё не читается
    // как кликабельный элемент.
    setMouseTracking(true);
}

QSize TabBar::tabSizeHint(int index) const {
    // Поля подписи по 11 px на сторону, как у закладки «Основное» окна
    // платформы 8.3.27 при 100 %: подпись 57 px, ячейка 80 px (225..304).
    // Подпись рисуется обычным начертанием, поэтому и метрики обычные
    // (ADR-0148); 28 px превью брало с собственного снимка (ADR-0159).
    const QFontMetrics metrics(style::font(style::kTabFontPixels));
    const int width = metrics.horizontalAdvance(tabText(index)) + 22;
    return QSize(std::max(width, 40), style::kTabHeight);
}

void TabBar::paintEvent(QPaintEvent*) {
    if (count() == 0) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const int barHeight = height();
    // Лента закладок — верх «листа» страницы: у платформы 8.3.27 она белая, а
    // закладки — коробочки с рамкой: неоткрытая залита #EBEBEB, открытая белая
    // и сливается с листом страницы (ADR-0148).  Верхняя линия принадлежит
    // самим закладкам (у платформы она есть только над ними), линия-стык снизу
    // идёт во всю ширину и цветом рамки (ADR-0158).
    painter.fillRect(rect(), style::pageBackground());
    painter.fillRect(QRect(0, barHeight - 1, width(), 1), style::kTabBorder);

    const int active = currentIndex();
    const auto paintTab = [&](int index, bool selected) {
        QRect cell = tabRect(index);
        if (!cell.isValid() || cell.width() < 8) {
            return;
        }
        // Ячейка занимает всю высоту ленты: открытая закладка доходит до
        // линии-стыка и закрашивает её листом страницы.
        cell.setTop(0);
        cell.setBottom(selected ? barHeight : barHeight - 2);
        const QColor fill = selected ? style::pageBackground()
                                     : (index == hovered_ ? style::kHover : style::kTabBackground);
        painter.fillRect(cell, fill);
        painter.setPen(style::kTabBorder);
        // Верхняя линия ячейки не накрывает столбец правой рамки: у клиента
        // в столбце стыка верхней линии нет — 224-я строка идёт кусками
        // 225..303, 305..372, а рамка начинается строкой ниже (ADR-0159).
        painter.drawLine(cell.left(), cell.top(), cell.right() - 1, cell.top());
        const int borderTop = cell.top() + 1;
        // Стык закладок — одна строка: у клиента рамка принадлежит левой
        // закладке (304, 373, 467…), а соседняя начинается сразу за ней.
        // Превью рисовало обе рамки, и стык выходил вдвое толще (ADR-0159).
        painter.drawLine(cell.right(), borderTop, cell.right(), cell.bottom());
        if (index == 0) {
            // Левый край ленты — рамка поля страницы: у клиента по x=224 она
            // идёт от строки под верхней линией.
            painter.drawLine(cell.left(), borderTop, cell.left(), cell.bottom());
        }

        const QFont labelFont = style::font(style::kTabFontPixels);
        const QFontMetrics metrics(labelFont);
        const int lineHeight = metrics.ascent() + metrics.descent();
        // Строка подписи считается по полосе подписи ленты, а не по высоте
        // ячейки: у открытой ячейка выше на строку линии-стыка, и подпись
        // съезжала на 1 px вниз.  У клиента обе подписи стоят на одной строке
        // (232-я при ленте 224…251), базовая линия — на 18 px от кромки
        // (ADR-0159).
        const int captionBand = barHeight - 1;
        const int lineTop = cell.top() + (captionBand - lineHeight) / 2;
        const QRectF textFrame(cell.left() + 6.0, lineTop, cell.width() - 12.0, lineHeight);
        const QString label = metrics.elidedText(tabText(index), Qt::ElideRight,
                                                std::max(10, int(textFrame.width())));
        painter.setFont(labelFont);
        // Подпись закладки у платформы одного цвета и начертания для открытой
        // и соседних: #333333, обычный шрифт.
        painter.setPen(QColor(0x33, 0x33, 0x33));
        painter.drawText(textFrame, Qt::AlignHCenter | Qt::AlignTop, label);
    };

    for (int index = 0; index < count(); ++index) {
        if (index != active) {
            paintTab(index, false);
        }
    }
    if (active >= 0 && active < count()) {
        paintTab(active, true);
    }
}

void TabBar::mouseMoveEvent(QMouseEvent* event) {
    const int index = tabAt(event->position().toPoint());
    if (index != hovered_) {
        hovered_ = index;
        update();
    }
    QTabBar::mouseMoveEvent(event);
}

void TabBar::leaveEvent(QEvent* event) {
    if (hovered_ != -1) {
        hovered_ = -1;
        update();
    }
    QTabBar::leaveEvent(event);
}

TabWidget::TabWidget(QWidget* parent) : QTabWidget(parent) {
    setFont(style::font());
    setTabBar(new TabBar(this));
    // Панель страницы — белый «лист» (у гаммы «1С»); у остальных гамм это
    // прежний фон формы.  Рамку листа рисует системный paintEvent по этому
    // стилю, поэтому paintEvent панели только дописывает линию-стык ленты
    // закладок и не перекрывает лист и рамку.  Лента закладок стоит вплотную к
    // рамке листа: у клиента 8.3.27 первая закладка занимает 224…304, то есть
    // начинается столбцом рамки, а подпись отстоит от кромки на 12 px
    // (ADR-0162); прежние 8 px сдвигали всю ленту вправо.
    setStyleSheet(QStringLiteral("QTabWidget::pane { border-left: 1px solid %1;"
                                 " border-right: 1px solid %1; border-bottom: 1px solid %1;"
                                 " background: %2; }"
                                 " QTabWidget::tab-bar { left: 0px; }")
                      .arg(style::kTabBorder.name(), style::pageBackground().name()));
}

void TabWidget::paintEvent(QPaintEvent* event) {
    QTabWidget::paintEvent(event);
    // Линия-стык ленты закладок идёт во всю ширину листа: у клиента 8.3.27
    // колонка 251 тянется от 224 до 960, хотя закладки кончаются на 901
    // (ADR-0158).  Лента закладок уже листа, поэтому её нижнюю линию рисует
    // панель: сами закладки стоят выше и закрывают её своим фоном, а над
    // открытой закладки линии нет — она сливается с листом.
    const QTabBar* bar = tabBar();
    if (bar == nullptr || bar->height() <= 0) {
        return;
    }
    QPainter painter(this);
    painter.setPen(style::kTabBorder);
    const int y = bar->y() + bar->height() - 1;
    painter.drawLine(0, y, width(), y);
}

Separator::Separator(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize Separator::sizeHint() const {
    return QSize(100, 9);
}

void Separator::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setPen(style::kFieldBorder);
    painter.drawLine(0, height() / 2, width(), height() / 2);
}

} // namespace v8::formui
