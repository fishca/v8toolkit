#pragma once

#include <QPixmap>
#include <QSlider>
#include <QWidget>

namespace v8::formui {

/// Индикатор 1С: белая дорожка с рамкой #a0a0a0 и зелёная заливка.  Процент
/// показывается отдельной надписью формы, как свойством «ОтображатьПроцент»
/// в 1С, а не текстом поверх дорожки.
class ProgressBar : public QWidget {
public:
    explicit ProgressBar(QWidget* parent = nullptr);

    void setValue(int value);
    int value() const {
        return value_;
    }
    void setRange(int minimum, int maximum);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    int value_ = 0;
    int minimum_ = 0;
    int maximum_ = 100;
};

/// Ползунок 1С: серая дорожка и белая выпуклая ручка.  QSlider взят ради
/// перетаскивания и клавиатуры, но рисуется целиком вручную.
class TrackBar : public QSlider {
public:
    explicit TrackBar(QWidget* parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
};

/// Поле картинки: рисует изображение по центру без рамки, как 1С.
class Picture : public QWidget {
public:
    explicit Picture(QWidget* parent = nullptr);

    void setPixmap(const QPixmap& pixmap);
    const QPixmap& pixmap() const {
        return pixmap_;
    }

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QPixmap pixmap_;
};

} // namespace v8::formui
