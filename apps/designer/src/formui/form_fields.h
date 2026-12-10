#pragma once

#include <functional>
#include <vector>

#include <QAbstractButton>
#include <QColor>
#include <QDate>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QStringList>
#include <QWidget>

class QHBoxLayout;
class QVBoxLayout;

namespace v8::formui {

/// Надпись формы: декорация, заголовок, подсказка или гиперссылка.  Своя
/// обёртка над QLabel нужна ради единого шрифта формы и палитры: QLabel по
/// умолчанию берёт цвета системной темы, а текст формы окрашен оттенком
/// активной гаммы независимо от темы Windows.
class Label : public QLabel {
public:
    explicit Label(const QString& text = QString(), QWidget* parent = nullptr);

    void setBold(bool bold);
    void setMuted(bool muted);
    void setLink(bool link);
    /// Цвет текста из формы (`<TextColor>`): красный «Отгрузка клиенту
    /// запрещена», зелёные заголовки разделов.  Невалидный цвет оставляет
    /// цвет гаммы.
    void setTextColor(const QColor& color);

    /// Заголовок раздела: полужирный кегль формы и акцентный цвет гаммы.
    void setHeading(bool heading);

    /// Крупный заголовок страницы: 20 px, акцентный цвет гаммы.
    void setTitle(bool title);
};

/// Строка поля формы: подпись справа от колонки и сам редактор.  В 1С подписи
/// полей выровнены по правому краю и заканчиваются двоеточием, поэтому поля
/// одной группы начинаются на одной вертикали.
class FieldRow : public QWidget {
public:
    FieldRow(const QString& caption, QWidget* field, QWidget* parent = nullptr);

    void setCaptionWidth(int width);
    /// Растягивать ли само поле на всю ширину строки.  Для поля с
    /// `HorizontalStretch=true` пружина после поля снимается: иначе
    /// свободное место уходит в неё, а поле остаётся своего размера.
    void setFieldExpanding(bool expanding);
    /// Ширина подписи с учётом двоеточия и небольшого зазора — по ней
    /// выравнивается колонка подписей в группе.
    int captionNaturalWidth() const;
    /// Редактор строки.  Нужен снимку геометрии (`--form-preview-dump`): у
    /// поля с подписью слева рамка контрола — это редактор, а не вся строка.
    QWidget* fieldWidget() const {
        return field_;
    }

private:
    Label* caption_ = nullptr;
    QWidget* field_ = nullptr;
    QHBoxLayout* layout_ = nullptr;
    bool fieldExpanding_ = false;
};

/// Поле ввода 1С: белая рамка #a0a0a0, высота 25 px и встроенная кнопка
/// выбора, списка, календаря или «перейти» справа.  Наследники QLineEdit,
/// чтобы форма получала обычные text()/setText(), курсор и выделение
/// бесплатно.  Кнопки стоят внутри рамки полосами по 20 px, между ними и
/// слева от них — линия цвета рамки: так у клиента 8.3.27 нарисованы
/// «Статус» (273…454 с полосой 434…453) и «Организация» (789…949 с полосами
/// 908…927 и 929…948, ADR-0158).
class LineEdit : public QLineEdit {
public:
    enum class FieldButton { None, Choice, List, Calendar, Goto };

    explicit LineEdit(QWidget* parent = nullptr);

    void setFieldButton(FieldButton button);
    /// Полный набор полос справа: кнопки стоят слева направо в порядке
    /// перечисления, последняя — у правой грани рамки, как в 1С («Организация»:
    /// текст, список, «перейти»).
    void setFieldButtons(const std::vector<FieldButton>& buttons);
    /// Добавить ещё одну полосу правее уже стоящих.  Так выглядит строка с
    /// двумя кнопками у платформы: «Организация» — список и «перейти».
    void addFieldButton(FieldButton button);
    FieldButton fieldButton() const {
        return buttonKinds_.empty() ? FieldButton::None : buttonKinds_.front();
    }
    const std::vector<FieldButton>& fieldButtons() const {
        return buttonKinds_;
    }
    /// Ширина одной полосы кнопки внутри рамки поля.
    static constexpr int kSegmentWidth = 20;
    void setFieldButtonHandler(std::function<void()> handler);
    /// Цвет значения (`TextColor` формы): отклонённая сумма в 1С красная.
    /// Невалидный цвет возвращает обычный цвет текста гаммы.
    void setValueColor(const QColor& color);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void changeEvent(QEvent* event) override;

    /// Вызывается после нажатия на встроенную кнопку; наследники открывают
    /// свой список или календарь.
    virtual void onFieldButtonClicked();

private:
    void activateFieldButton();
    void positionFieldButtons();
    void updateFieldMargins();
    void updatePalette();
    void applyFieldStyle();

    std::vector<FieldButton> buttonKinds_;
    std::vector<QWidget*> buttons_;
    std::function<void()> buttonHandler_;
    QColor valueColor_;
};

/// Многострочное поле ввода: та же рамка, что у однострочного, но с
/// внутренней прокруткой.
class TextEdit : public QPlainTextEdit {
public:
    explicit TextEdit(QWidget* parent = nullptr);
};

/// Поле выбора: текст текущего значения и кнопка списка.  Список открывается
/// в отдельном всплывающем окне с белым фоном и синим выделением, как в 1С.
class ComboField : public LineEdit {
public:
    explicit ComboField(QWidget* parent = nullptr);

    void setItems(const QStringList& items);
    const QStringList& items() const {
        return items_;
    }
    int currentIndex() const {
        return currentIndex_;
    }
    void setCurrentIndex(int index);
    QString currentText() const;

protected:
    void onFieldButtonClicked() override;

private:
    QStringList items_;
    int currentIndex_ = -1;
};

/// Поле ввода с кнопкой выбора: значение остаётся текстом, а «…» открывает
/// список выбора (в настоящей форме — форму выбора объекта).
class ChoiceField : public LineEdit {
public:
    explicit ChoiceField(QWidget* parent = nullptr);

    void setItems(const QStringList& items);
    const QStringList& items() const {
        return items_;
    }
    int currentIndex() const {
        return currentIndex_;
    }
    void setCurrentIndex(int index);
    QString currentText() const;

protected:
    void onFieldButtonClicked() override;

private:
    QStringList items_;
    int currentIndex_ = -1;
};

/// Поле даты: текст в формате дд.мм.гггг и кнопка календаря.
class DateField : public LineEdit {
public:
    explicit DateField(QWidget* parent = nullptr);

    QDate date() const {
        return date_;
    }
    void setDate(const QDate& date);

protected:
    void onFieldButtonClicked() override;

private:
    QDate date_;
};

/// Флажок 1С: квадрат 15×15 с рамкой, тёмная галочка, подпись справа.
class CheckBox : public QAbstractButton {
public:
    explicit CheckBox(const QString& text = QString(), QWidget* parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
};

/// Переключатель 1С: круг 15×15, выбранный вариант помечен зелёной точкой
/// (в палитре «Такси» — #009646, а не синим акцентом).
class RadioButton : public QAbstractButton {
public:
    explicit RadioButton(const QString& text = QString(), QWidget* parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
};

} // namespace v8::formui
