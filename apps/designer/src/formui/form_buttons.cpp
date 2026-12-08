#include "form_buttons.h"

#include "form_style.h"

#include <QEnterEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QPen>

#include <algorithm>

namespace v8::formui {

Button::Button(const QString& text, QWidget* parent) : QAbstractButton(parent) {
    setText(text);
    setFont(style::font());
    setCursor(Qt::ArrowCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void Button::setKind(Kind kind) {
    kind_ = kind;
    updateGeometry();
    update();
}

void Button::setPixmap(const QPixmap& pixmap) {
    pixmap_ = pixmap;
    updateGeometry();
    update();
}

void Button::setGlyph(Glyph glyph) {
    glyph_ = glyph;
    updateGeometry();
    update();
}

void Button::setIconOnly(bool iconOnly) {
    iconOnly_ = iconOnly;
    updateGeometry();
    update();
}

void Button::setDropDown(bool dropDown) {
    dropDown_ = dropDown;
    updateGeometry();
    update();
}

void Button::setPadding(int padding) {
    padding_ = padding;
    updateGeometry();
    update();
}

QSize Button::sizeHint() const {
    QFont textFont = font();
    if (kind_ == Kind::Primary) {
        textFont.setWeight(QFont::DemiBold);
    }
    const QFontMetrics metrics(textFont);
    int width = 0;
    if (iconOnly_) {
        width = kind_ == Kind::Flat ? 25 : 30;
    } else {
        const int padding = padding_ >= 0 ? padding_ * 2 : (kind_ == Kind::Flat ? 14 : 24);
        width = metrics.horizontalAdvance(text()) + padding;
        if (glyph_ != Glyph::None || hasPixmap()) {
            width += 16 + (text().isEmpty() ? 0 : 4);
        }
        if (dropDown_) {
            width += 12;
        }
    }
    int height = style::kButtonHeight;
    if (kind_ == Kind::Hyperlink) {
        height = 17;
    } else if (kind_ == Kind::Flat) {
        height = style::kFlatButtonHeight;
    }
    return QSize(std::max(width, 26), height);
}

QSize Button::minimumSizeHint() const {
    return sizeHint();
}

void Button::enterEvent(QEnterEvent* event) {
    QAbstractButton::enterEvent(event);
    update();
}

void Button::leaveEvent(QEvent* event) {
    QAbstractButton::leaveEvent(event);
    update();
}

void Button::paintContent(QPainter& painter, const QRectF& rect) {
    QFont textFont = font();
    if (kind_ == Kind::Primary) {
        textFont.setWeight(QFont::DemiBold);
    }
    painter.setFont(textFont);
    const QFontMetrics metrics(textFont);
    const bool hasGlyph = glyph_ != Glyph::None || hasPixmap();
    const int iconSize = 16;
    const int gap = hasGlyph && !iconOnly_ && !text().isEmpty() ? 4 : 0;
    const int textWidth = iconOnly_ ? 0 : metrics.horizontalAdvance(text());
    const int contentWidth = (hasGlyph ? iconSize : 0) + gap + textWidth;
    const QRectF area = rect.adjusted(0, 0, dropDown_ ? -12 : 0, 0);
    int x = static_cast<int>(area.center().x() - contentWidth / 2.0);
    x = std::max(x, static_cast<int>(rect.left()) + 4);
    const int centerY = static_cast<int>(rect.center().y());

    if (hasGlyph) {
        const QRectF iconRect(x, centerY - iconSize / 2.0, iconSize, iconSize);
        if (!isEnabled()) {
            painter.setOpacity(0.45);
        }
        if (hasPixmap()) {
            // Картинка конфигурации: вписываем в квадрат значка, сохраняя
            // пропорции — у 1С пиктограммы 16×16 и 24×24 приходят разными
            // файлами (ADR-0136).
            const QPixmap scaled = pixmap_.scaled(iconSize, iconSize, Qt::KeepAspectRatio,
                                                  Qt::SmoothTransformation);
            painter.drawPixmap(
                QRectF(iconRect.center().x() - scaled.width() / 2.0,
                       iconRect.center().y() - scaled.height() / 2.0,
                       scaled.width(), scaled.height()),
                scaled, QRectF(scaled.rect()));
        } else {
            paintGlyph(painter, glyph_, iconRect);
        }
        painter.setOpacity(1.0);
        x += iconSize + gap;
    }

    if (!iconOnly_ && !text().isEmpty()) {
        const int right = static_cast<int>(rect.right()) - (dropDown_ ? 12 : 0);
        const int available = std::max(10, right - x);
        const QString label = metrics.elidedText(text(), Qt::ElideRight, available);
        QColor color = style::kText;
        if (!isEnabled()) {
            color = style::kDisabledText;
        } else if (kind_ == Kind::Primary) {
            color = style::kPrimaryText;
        }
        painter.setPen(color);
        painter.drawText(QRectF(x, rect.top(), available, rect.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, label);
    }

    if (dropDown_) {
        const QPointF p(rect.right() - 9.0, rect.center().y());
        painter.setPen(isEnabled() ? style::kMuted : style::kDisabledText);
        painter.drawLine(p + QPointF(-3, -2), p + QPointF(0, 2));
        painter.drawLine(p + QPointF(0, 2), p + QPointF(3, -2));
    }
}

void Button::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

    if (kind_ == Kind::Hyperlink) {
        QFont linkFont = font();
        linkFont.setUnderline(true);
        painter.setFont(linkFont);
        painter.setPen(isEnabled() ? style::kLink : style::kDisabledText);
        painter.drawText(bounds, Qt::AlignLeft | Qt::AlignVCenter, text());
        return;
    }

    if (kind_ == Kind::Flat) {
        if (isEnabled() && (underMouse() || isDown())) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(isDown() ? style::kSelected : style::kHover);
            painter.drawRoundedRect(bounds, style::kButtonRadius, style::kButtonRadius);
        }
        painter.setPen(isEnabled() ? style::kText : style::kDisabledText);
        paintContent(painter, bounds);
        return;
    }

    // Fluent: плоская заливка, одна обводка и радиус 4 px.  Градиент и
    // нижняя «тень» остались у классических контролов 1С; здесь они делали
    // кнопку тяжёлой рядом с плоскими полями и закладками.
    QColor fill = style::kFieldBackground;
    QColor border = style::kButtonBorder;

    if (!isEnabled()) {
        fill = style::kButtonDisabledFace;
        border = style::kButtonDisabledBorder;
    } else if (kind_ == Kind::Primary) {
        // У акцентной кнопки тоже есть наведение и нажатие: иначе она
        // выглядит «мёртвой» рядом с обычными, у которых состояния есть.
        fill = isDown() ? style::kButtonPrimaryBottom : style::kButtonPrimaryTop;
        border = isDown() ? style::kButtonPrimaryBorderBottom
                          : (underMouse() ? style::kFocus : style::kButtonPrimaryBorder);
    } else if (isDown()) {
        fill = style::kSelected;
        border = style::kFocus;
    } else if (underMouse()) {
        fill = style::kHover;
        border = style::kButtonHoverBorder;
    }

    painter.setPen(QPen(border, 1.0));
    painter.setBrush(fill);
    painter.drawRoundedRect(bounds, style::kButtonRadius, style::kButtonRadius);

    paintContent(painter, bounds);
}

} // namespace v8::formui
