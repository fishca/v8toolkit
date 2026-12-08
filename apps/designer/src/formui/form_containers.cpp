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
    layout_->setContentsMargins(3, 1, 3, 1);
    // Плоские командные кнопки без зазора сливаются в одну строку.
    layout_->setSpacing(3);
}

void CommandBar::addButton(Button* button, bool flat) {
    if (flat) {
        button->setKind(Button::Kind::Flat);
    }
    layout_->addWidget(button);
}

void CommandBar::addSeparator() {
    layout_->addWidget(new CommandBarSeparator(this));
}

void CommandBar::addStretch() {
    layout_->addStretch(1);
}

void CommandBar::addWidget(QWidget* widget) {
    layout_->addWidget(widget);
}

void CommandBar::addSpacing(int pixels) {
    layout_->addSpacing(pixels);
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
    setFont(style::font());
    setExpanding(false);
    setDrawBase(false);
    setUsesScrollButtons(false);
    setElideMode(Qt::ElideRight);
    // Подсветка наведения: у неактивной закладки подпись без неё не читается
    // как кликабельный элемент.
    setMouseTracking(true);
}

QSize TabBar::tabSizeHint(int index) const {
    // Поля подписи по 14 px на сторону, как у закладки «Основное» окна
    // платформы 8.3.27 при 100 %: подпись 52 px, ячейка 80 px.  Подпись
    // рисуется обычным начертанием, поэтому и метрики обычные (ADR-0148).
    const QFontMetrics metrics(style::font(style::kFontPixels));
    const int width = metrics.horizontalAdvance(tabText(index)) + 28;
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
    // и сливается с листом страницы (ADR-0148).  Верхняя линия ленты и
    // линия-стык снизу идут во всю ширину и цветом рамки.
    painter.fillRect(rect(), style::pageBackground());
    painter.fillRect(QRect(0, 0, width(), 1), style::kTabBorder);
    painter.fillRect(QRect(0, barHeight - 1, width(), 1), style::kTabBorder);

    const int active = currentIndex();
    const auto paintTab = [&](int index, bool selected) {
        QRect cell = tabRect(index);
        if (!cell.isValid() || cell.width() < 8) {
            return;
        }
        // Ячейка занимает всю высоту ленты: открытая закладка доходит до
        // линии-стыка и закрашивает её листом страницы.
        cell.setTop(1);
        cell.setBottom(selected ? barHeight : barHeight - 2);
        const QColor fill = selected ? style::pageBackground()
                                     : (index == hovered_ ? style::kHover : style::kTabBackground);
        painter.fillRect(cell, fill);
        painter.setPen(style::kTabBorder);
        // Рамка с трёх сторон: снизу у открытой закладки её нет — она
        // сливается с листом.
        painter.drawLine(cell.left(), cell.top(), cell.left(), cell.bottom());
        painter.drawLine(cell.left(), cell.top(), cell.right(), cell.top());
        painter.drawLine(cell.right(), cell.top(), cell.right(), cell.bottom());

        const QFont labelFont = style::font(style::kFontPixels);
        const QFontMetrics metrics(labelFont);
        const int lineHeight = metrics.ascent() + metrics.descent();
        const int lineTop = cell.top() + (cell.height() - lineHeight) / 2;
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
    // стилю, поэтому своего paintEvent у панели нет: перекрыв его, панель
    // теряет и лист, и рамку.
    setStyleSheet(QStringLiteral("QTabWidget::pane { border-left: 1px solid %1;"
                                 " border-right: 1px solid %1; border-bottom: 1px solid %1;"
                                 " background: %2; }")
                      .arg(style::kTabBorder.name(), style::pageBackground().name()));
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
