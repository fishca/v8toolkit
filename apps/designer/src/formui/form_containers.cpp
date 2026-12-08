#include "form_containers.h"

#include "form_buttons.h"
#include "form_style.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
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
    // Панель с фоном в 1С занимает всю ширину контейнера: серая панель
    // «Состояние ЭДО» тянется до правого края страницы, хотя её поля уже.
    // Политика Preferred оставляет ширину за раскладкой — родитель может как
    // растянуть группу, так и прижать её по GroupHorizontalAlign.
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

    if (frameVisible_ && !collapsed_) {
        painter.setPen(style::kBorderStrong);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(0.5, 10.5, width() - 1.0, height() - 11.0), 4, 4);
    }

    if (!hasTitle()) {
        return;
    }

    const QFontMetrics metrics(font());
    const int titleWidth = metrics.horizontalAdvance(title_);
    const int titleX = collapsible_ ? 22 : 10;
    if (frameVisible_ && !collapsed_) {
        painter.fillRect(QRectF(titleX - 3.0, 2.0, titleWidth + 7.0, 17.0), style::kFormBackground);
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

void CommandBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), style::kFormBackground);
    painter.setPen(style::kBorder);
    painter.drawLine(0, height() - 1, width(), height() - 1);
}

TabBar::TabBar(QWidget* parent) : QTabBar(parent) {
    setFont(style::font());
    setExpanding(false);
    setDrawBase(false);
    setUsesScrollButtons(false);
    setElideMode(Qt::ElideRight);
    // Подсветка наведения: на плоской ленте закладок подпись без неё не
    // читается как кликабельный элемент.
    setMouseTracking(true);
}

QSize TabBar::tabSizeHint(int index) const {
    // Ширина считается по полужирному начертанию: активная закладка рисуется
    // DemiBold, и её подпись не должна обрезаться при переключении.  34 px —
    // это зазор по 2 px на сторону плюс поля подписи.
    const QFontMetrics metrics(style::font(style::kFontPixels, true));
    const int width = metrics.horizontalAdvance(tabText(index)) + 34;
    return QSize(std::max(width, 78), style::kTabHeight);
}

void TabBar::paintEvent(QPaintEvent*) {
    if (count() == 0) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const int barHeight = height();
    const qreal baseline = barHeight - 1.0;

    // Лента закладок лежит на фоне формы; общая линия внизу отделяет её от
    // панели страницы, но активная закладка эту линию накрывает.
    painter.fillRect(rect(), style::kFormBackground);
    painter.setPen(QPen(style::kTabBorder, 1));
    painter.drawLine(QPointF(0, baseline + 0.5), QPointF(width(), baseline + 0.5));

    // «Книжный» корешок: скруглённый верх, прямой низ.
    const auto tabShape = [](const QRectF& frame, qreal radius) {
        QPainterPath path;
        path.moveTo(frame.left(), frame.bottom());
        path.lineTo(frame.left(), frame.top() + radius);
        path.quadTo(frame.left(), frame.top(), frame.left() + radius, frame.top());
        path.lineTo(frame.right() - radius, frame.top());
        path.quadTo(frame.right(), frame.top(), frame.right(), frame.top() + radius);
        path.lineTo(frame.right(), frame.bottom());
        path.closeSubpath();
        return path;
    };

    const int active = currentIndex();
    const auto paintTab = [&](int index, bool selected) {
        const QRect raw = tabRect(index);
        if (!raw.isValid() || raw.width() < 8) {
            return;
        }
        const QRectF frame =
            QRectF(raw).adjusted(2.0, 3.0, -2.0, 0.0);
        // Активная закладка доходит до линии и сливается с панелью страницы,
        // остальные останавливаются над линией.
        const qreal bottom = selected ? barHeight : baseline;
        QRectF shapeFrame = frame;
        shapeFrame.setBottom(bottom);
        painter.setPen(QPen(style::kTabBorder, 1));
        painter.setBrush(selected ? style::kFormBackground
                                  : (index == hovered_ ? style::kHover : style::kTabBackground));
        painter.drawPath(tabShape(shapeFrame, 5.0));

        if (selected) {
            // Акцентная полоса у верхней кромки вместо прежнего подчёркивания:
            // она заметно помечает открытую закладку.
            QPen accent(style::kFocus, 2);
            accent.setCapStyle(Qt::RoundCap);
            painter.setPen(accent);
            const qreal inset = 7.0;
            painter.drawLine(QPointF(shapeFrame.left() + inset, shapeFrame.top() + 1.5),
                             QPointF(shapeFrame.right() - inset, shapeFrame.top() + 1.5));
        }

        QRectF textFrame = frame.adjusted(6.0, 0.0, -6.0, 0.0);
        textFrame.setBottom(bottom);
        const QFont labelFont = selected ? style::font(style::kFontPixels, true) : font();
        const QFontMetrics metrics(labelFont);
        const QString label =
            metrics.elidedText(tabText(index), Qt::ElideRight,
                               std::max(10, int(textFrame.width())));
        painter.setFont(labelFont);
        painter.setPen(selected ? style::kHeading
                                : (index == hovered_ ? style::kText : style::kMuted));
        painter.drawText(textFrame, Qt::AlignCenter, label);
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
    setStyleSheet(QStringLiteral("QTabWidget::pane { border-left: 1px solid %1;"
                                 " border-right: 1px solid %1; border-bottom: 1px solid %1;"
                                 " background: %2; }")
                      .arg(style::kTabBorder.name(), style::kFormBackground.name()));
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
