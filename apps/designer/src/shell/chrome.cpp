#include "chrome.h"

#include "theme.h"

#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QPalette>
#include <QPaintEvent>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>

#ifdef V8_WITH_QLEMENTINE
#include <oclero/qlementine/Common.hpp>
#include <oclero/qlementine/widgets/Label.hpp>
#endif

namespace v8::shell {

QLabel* label(const QString& text, LabelRole role, QWidget* parent) {
#ifdef V8_WITH_QLEMENTINE
    using oclero::qlementine::TextRole;
    TextRole textRole = TextRole::Subtitle;
    switch (role) {
    case LabelRole::Title:
        textRole = TextRole::H4;
        break;
    case LabelRole::Section:
        textRole = TextRole::H5;
        break;
    case LabelRole::Hint:
        textRole = TextRole::Subtitle;
        break;
    }
    // Qlementine::Label сам следит за палитрой приложения: после смены
    // оформления подпись получает шрифт и цвет роли заново.
    return new oclero::qlementine::Label(text, textRole, parent);
#else
    auto* result = new QLabel(text, parent);
    const int pixels = role == LabelRole::Title ? 18 : (role == LabelRole::Section ? 13 : 12);
    result->setFont(font(pixels, role != LabelRole::Hint));
    QPalette palette = result->palette();
    const QColor color = role == LabelRole::Hint ? tokens().secondary : tokens().text;
    palette.setColor(QPalette::WindowText, color);
    palette.setColor(QPalette::Text, color);
    result->setPalette(palette);
    return result;
#endif
}

QLabel* hintLabel(const QString& text, QWidget* parent) {
    return label(text, LabelRole::Hint, parent);
}

TreeFilterEdit::TreeFilterEdit(const QString& placeholder, QWidget* parent)
    : QLineEdit(parent) {
    setPlaceholderText(placeholder);
    setClearButtonEnabled(true);
    setMinimumHeight(28);
}

void TreeFilterEdit::keyPressEvent(QKeyEvent* event) {
    // Esc в поиске 1С снимает фильтр и возвращает к дереву, а не закрывает
    // окно/диалог: событие поглощается, поле остаётся на месте.
    if (event->key() == Qt::Key_Escape) {
        clear();
        event->accept();
        return;
    }
    QLineEdit::keyPressEvent(event);
}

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
    title_ = label(QStringLiteral("Конфигуратор"), LabelRole::Section, this);
    subtitle_ = label(QString(), LabelRole::Hint, this);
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
    // Шрифт и цвет подписей — из ролей Qlementine: они обновились вместе с
    // палитрой приложения, здесь остаётся только перерисовать полосу.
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

Separator::Separator(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize Separator::sizeHint() const {
    return QSize(1, 1);
}

void Separator::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setPen(QPen(tokens().stroke, 1));
    painter.drawLine(0, 0, width(), 0);
}

} // namespace v8::shell
