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
    // Подсветка наведения: у неактивной закладки подпись без неё не читается
    // как кликабельный элемент.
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

    // Закладки страниц формы — «корешки» платформы: неактивная закладка
    // залита цветом ленты и обведена рамкой, активная сливается с панелью
    // страницы и помечена акцентной полосой у верхней кромки.  Плоская лента
    // остаётся у закладок окон Конфигуратора: у гаммы без отдельного «листа»
    // страницы подпись без рамки не читается как закладка — на «Акве» лента и
    // поле страницы одного цвета.
    painter.fillRect(rect(), style::kFormBackground);
    // Линия-стык страницы — целыми пикселями и без сглаживания: под закладками
    // она видна на просвет между рамками, и полутон вместо линии читается как
    // грязь.
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(QRectF(0.0, baseline, width(), 1.0), style::kTabBorder);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Корешок: скруглённый верх, прямой низ.
    const auto bookmarkShape = [](const QRectF& frame, qreal radius) {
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
        // Зазор по 2 px на сторону: рамки соседних закладок не сливаются в
        // сплошную линию, а подсветка наведения видна целиком.
        QRectF frame = QRectF(raw).adjusted(2.0, 3.0, -2.0, 0.0);
        // Активная закладка доходит до линии и сливается с панелью страницы,
        // остальные останавливаются над линией.
        frame.setBottom(selected ? barHeight : baseline);
        painter.setPen(QPen(style::kTabBorder, 1));
        painter.setBrush(selected ? style::pageBackground()
                                  : (index == hovered_ ? style::kHover : style::kTabBackground));
        painter.drawPath(bookmarkShape(frame, 5.0));

        if (selected) {
            // Акцентная полоса у верхней кромки: рамка сливается с панелью, и
            // без неё открытая закладка отличается только начертанием.
            QPen accent(style::kFocus, 2);
            accent.setCapStyle(Qt::RoundCap);
            painter.setPen(accent);
            const qreal inset = 7.0;
            painter.drawLine(QPointF(frame.left() + inset, frame.top() + 2.0),
                             QPointF(frame.right() - inset, frame.top() + 2.0));
        }

        const QFont labelFont = selected ? style::font(style::kFontPixels, true) : font();
        const QFontMetrics metrics(labelFont);
        const QRectF textFrame = frame.adjusted(6.0, 0.0, -6.0, 0.0);
        const QString label =
            metrics.elidedText(tabText(index), Qt::ElideRight,
                               std::max(10, int(textFrame.width())));
        painter.setFont(labelFont);
        painter.setPen(selected ? style::kText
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
    // Панель страницы — белый «лист» (у гаммы «1С»); у остальных гамм это
    // прежний фон формы.
    setStyleSheet(QStringLiteral("QTabWidget::pane { border-left: 1px solid %1;"
                                 " border-right: 1px solid %1; border-bottom: 1px solid %1;"
                                 " background: %2; }")
                      .arg(style::kTabBorder.name(), style::pageBackground().name()));
}

void TabWidget::paintEvent(QPaintEvent*) {
    // Полосу закладок ставит конструктор, поэтому приведение без проверки типа.
    auto* bar = static_cast<TabBar*>(tabBar());
    if (bar == nullptr || bar->count() == 0) {
        return;
    }
    // QTabWidget отдаёт полосе закладок только её собственную ширину, поэтому
    // остаток ленты и линию-стык страницы до правой кромки рисует сама панель.
    // Без этого лента обрывалась за последней закладкой, а на гаммах, где фон
    // формы и поле страницы одного цвета, страница сливалась с лентой.
    QPainter painter(this);
    const int band = bar->geometry().bottom() + 1;
    painter.fillRect(QRect(0, 0, width(), band), style::kFormBackground);
    painter.fillRect(QRect(0, band - 1, width(), 1), style::kTabBorder);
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
