#pragma once

#include <QAbstractButton>
#include <QPixmap>
#include <QString>

#include "form_icons.h"

namespace v8::formui {

/// Кнопка 1С: выпуклая белая с градиентом, жёлтая кнопка по умолчанию,
/// плоская кнопка командной панели и гиперссылка.  Одна кнопка вместо набора
/// QPushButton/QToolButton: у 1С все четыре вида — один элемент с разными
/// свойствами «Вид» и «Отображать».
class Button : public QAbstractButton {
public:
    enum class Kind {
        Normal, ///< обычная выпуклая кнопка формы
        Primary, ///< кнопка по умолчанию: жёлтая, полужирная подпись
        Flat, ///< кнопка командной панели: без рамки, подсветка при наведении
        Hyperlink, ///< гиперссылка: синий подчёркнутый текст
    };

    explicit Button(const QString& text = QString(), QWidget* parent = nullptr);

    void setKind(Kind kind);
    Kind kind() const {
        return kind_;
    }

    /// Картинка элемента формы: общая картинка конфигурации растром.  Пока
    /// её нет, кнопка рисует значок палитры (`setGlyph`).
    void setPixmap(const QPixmap& pixmap);
    bool hasPixmap() const {
        return !pixmap_.isNull();
    }

    void setGlyph(Glyph glyph);
    Glyph glyph() const {
        return glyph_;
    }

    void setIconOnly(bool iconOnly);
    bool isIconOnly() const {
        return iconOnly_;
    }

    /// Горизонтальные поля подписи внутри кнопки.  1С в командной панели
    /// оставляет по 10 px с каждой стороны, у кнопок диалогов — по 12.
    /// -1 — поля по виду кнопки (умолчанию).
    void setPadding(int padding);
    int padding() const {
        return padding_;
    }

    void setDropDown(bool dropDown);
    bool hasDropDown() const {
        return dropDown_;
    }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void paintContent(QPainter& painter, const QRectF& rect);

    Kind kind_ = Kind::Normal;
    Glyph glyph_ = Glyph::None;
    QPixmap pixmap_;
    bool iconOnly_ = false;
    bool dropDown_ = false;
    int padding_ = -1;
};

} // namespace v8::formui
