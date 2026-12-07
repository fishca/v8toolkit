#include "chrome.h"

#include "theme.h"

#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPaintEvent>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>

namespace v8::shell {

namespace {

/// Перекрашивает QLabel без QSS: цвет текста задаётся палитрой виджета.
void setLabelColor(QLabel* label, const QColor& color) {
    if (label == nullptr) {
        return;
    }
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, color);
    palette.setColor(QPalette::Text, color);
    label->setPalette(palette);
}

} // namespace

AccentButton::AccentButton(const QString& text, QWidget* parent) : QPushButton(text, parent) {
    setCursor(Qt::PointingHandCursor);
    setFont(v8::shell::font(13, true));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize AccentButton::sizeHint() const {
    QSize size = QPushButton::sizeHint();
    size.setHeight(std::max(size.height(), controlHeight() + 4));
    return size;
}

void AccentButton::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    const Tokens& t = tokens();
    QColor background = t.accent;
    QColor foreground = t.onAccent;
    if (!isEnabled()) {
        background = t.controlFill;
        foreground = t.tertiary;
    } else if (isDown()) {
        background = t.accentPressed;
    } else if (underMouse()) {
        background = t.accentHover;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const qreal radius = borderRadius();
    const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(body, radius, radius);

    // Фокус рисуется кольцом внутри заливки: снаружи оно сливается с акцентом.
    if (hasFocus()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(t.onAccent, 1));
        painter.drawRoundedRect(body.adjusted(2, 2, -2, -2), radius - 1, radius - 1);
    }

    painter.setPen(foreground);
    painter.setFont(v8::shell::font(13, true));
    painter.drawText(rect(), Qt::AlignCenter | Qt::TextSingleLine, text());
}

HeaderBar::HeaderBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("appHeader"));
    auto* layout = new QHBoxLayout(this);
    const int pad = spacing();
    layout->setContentsMargins(pad + 6, pad, pad + 6, pad);
    layout->setSpacing(pad + 2);

    auto* icon = new QLabel(this);
    icon->setPixmap(QIcon(QStringLiteral(":/icons/v8toolkit_32.png")).pixmap(24, 24));
    icon->setFixedSize(24, 24);
    layout->addWidget(icon);

    auto* titles = new QVBoxLayout();
    titles->setContentsMargins(0, 0, 0, 0);
    titles->setSpacing(1);
    title_ = new QLabel(QStringLiteral("Конфигуратор"), this);
    subtitle_ = new QLabel(this);
    titles->addWidget(title_);
    titles->addWidget(subtitle_);
    layout->addLayout(titles);
    layout->addStretch(1);

    themeButton_ = new QPushButton(this);
    themeButton_->setObjectName(QStringLiteral("themeButton"));
    themeButton_->setCursor(Qt::PointingHandCursor);
    layout->addWidget(themeButton_);

    refreshAppearance();
}

void HeaderBar::setSubtitle(const QString& text) {
    if (subtitle_ != nullptr) {
        subtitle_->setText(text);
    }
}

void HeaderBar::refreshAppearance() {
    title_->setFont(v8::shell::font(15, true));
    subtitle_->setFont(v8::shell::font(12));
    setLabelColor(title_, tokens().text);
    setLabelColor(subtitle_, tokens().tertiary);
    update();
}

void HeaderBar::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.fillRect(rect(), tokens().window);
    // Разделитель под шапкой того же веса, что линия заголовка дока в
    // Qlementine: шапка читается отдельной полосой.
    painter.setPen(tokens().stroke);
    painter.drawLine(rect().bottomLeft(), rect().bottomRight());
}

Card::Card(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("panelCard"));
    setAutoFillBackground(false);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(spacing(), spacing(), spacing(), spacing());
    layout->setSpacing(spacing() / 2);
}

void Card::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Tokens& t = tokens();
    const qreal radius = borderRadius();
    const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setBrush(t.layer);
    painter.setPen(QPen(t.stroke, 1));
    painter.drawRoundedRect(body, radius, radius);
}

} // namespace v8::shell
