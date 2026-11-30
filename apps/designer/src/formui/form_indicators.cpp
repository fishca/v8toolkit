#include "form_indicators.h"

#include "form_style.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPen>
#include <QStyle>

#include <algorithm>

namespace v8::formui {

ProgressBar::ProgressBar(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void ProgressBar::setValue(int value) {
    value_ = std::clamp(value, minimum_, maximum_);
    update();
}

void ProgressBar::setRange(int minimum, int maximum) {
    minimum_ = minimum;
    maximum_ = std::max(minimum + 1, maximum);
    setValue(value_);
}

QSize ProgressBar::sizeHint() const {
    return QSize(180, 16);
}

void ProgressBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(style::kFieldBorder);
    painter.setBrush(style::kFieldBackground);
    painter.drawRect(track);

    const int span = maximum_ - minimum_;
    const double ratio = span > 0 ? static_cast<double>(value_ - minimum_) / span : 0.0;
    const QRectF inner = track.adjusted(1.0, 1.0, -1.0, -1.0);
    const QRectF fill(inner.left(), inner.top(), inner.width() * std::clamp(ratio, 0.0, 1.0),
                      inner.height());
    if (fill.width() >= 1.0) {
        painter.fillRect(fill, style::kGreen);
    }
}

TrackBar::TrackBar(QWidget* parent) : QSlider(Qt::Horizontal, parent) {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setFocusPolicy(Qt::StrongFocus);
}

QSize TrackBar::sizeHint() const {
    return QSize(180, 20);
}

void TrackBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const double grooveLeft = 7.0;
    const double grooveRight = width() - 7.0;
    const double centerY = height() / 2.0;
    QPen groovePen(style::kBorderStrong, 3.0, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(groovePen);
    painter.drawLine(QPointF(grooveLeft, centerY), QPointF(grooveRight, centerY));

    const int span = std::max(1, width() - 20);
    const int position =
        QStyle::sliderPositionFromValue(minimum(), maximum(), value(), span, false);
    const double thumbX = grooveLeft + 3.0 + position;
    const QRectF thumb(thumbX - 5.0, centerY - 8.0, 10.0, 16.0);

    QLinearGradient gradient(thumb.topLeft(), thumb.bottomLeft());
    if (isSliderDown() || underMouse()) {
        gradient.setColorAt(0.0, style::kButtonHoverTop);
        gradient.setColorAt(1.0, style::kButtonHoverBottom);
        painter.setPen(style::kButtonHoverBorder);
    } else {
        gradient.setColorAt(0.0, style::kFieldBackground);
        gradient.setColorAt(1.0, style::kButtonFaceBottom);
        painter.setPen(style::kFieldBorder);
    }
    painter.setBrush(gradient);
    painter.drawRoundedRect(thumb, 2.0, 2.0);
    painter.setBrush(Qt::NoBrush);
}

Picture::Picture(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void Picture::setPixmap(const QPixmap& pixmap) {
    pixmap_ = pixmap;
    updateGeometry();
    update();
}

QSize Picture::sizeHint() const {
    return pixmap_.isNull() ? QSize(32, 32) : pixmap_.size();
}

void Picture::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (pixmap_.isNull()) {
        painter.setPen(QColor(214, 214, 214));
        painter.setBrush(QColor(250, 250, 250));
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
        return;
    }
    const QPixmap scaled = pixmap_.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    painter.drawPixmap((width() - scaled.width()) / 2, (height() - scaled.height()) / 2, scaled);
}

} // namespace v8::formui
