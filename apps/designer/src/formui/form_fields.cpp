#include "form_fields.h"

#include "form_style.h"

#include <QCalendarWidget>
#include <QEnterEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include <algorithm>

namespace v8::formui {

namespace {

/// Встроенная кнопка поля: полоса внутри рамки, отделённая линией цвета
/// рамки, с пиктограммой платформы — треугольником списка, календарём,
/// точками выбора или значком «перейти» (ADR-0158).
class FieldButtonWidget final : public QWidget {
public:
    explicit FieldButtonWidget(LineEdit::FieldButton kind, QWidget* parent)
        : QWidget(parent), kind_(kind) {
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::ArrowCursor);
    }

    std::function<void()> onClicked;

    QSize sizeHint() const override {
        return QSize(LineEdit::kSegmentWidth, style::kFieldHeight - 2);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        const QRect frame = rect();
        const int cx = frame.center().x();
        const int cy = frame.center().y();

        // Полоса живёт внутри рамки поля: своей рамки и градиента у неё нет,
        // только подсветка при наведении.
        if (hovered_ || pressed_) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(style::kHover);
            painter.drawRect(frame);
        }

        painter.setBrush(style::kMuted);
        painter.setPen(Qt::NoPen);
        switch (kind_) {
        case LineEdit::FieldButton::List: {
            // Треугольник 5×3: у клиента 8.3.27 в поле «Статус» строки
            // 200…202 — 5, 3 и 1 px, центр полосы 443.
            const int top = cy - 2;
            painter.drawRect(QRect(cx - 2, top, 5, 1));
            painter.drawRect(QRect(cx - 1, top + 1, 3, 1));
            painter.drawRect(QRect(cx, top + 2, 1, 1));
            break;
        }
        case LineEdit::FieldButton::Calendar: {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(style::kMuted);
            const QRectF cal(cx - 4.5, cy - 4.5, 9.0, 9.0);
            painter.drawRect(QRectF(cal.left(), cal.top() + 2.0, cal.width(), cal.height() - 2.0));
            painter.drawLine(QPointF(cal.left(), cal.top() + 4.0),
                             QPointF(cal.right(), cal.top() + 4.0));
            painter.drawLine(QPointF(cal.left() + 2.0, cal.top()),
                             QPointF(cal.left() + 2.0, cal.top() + 3.0));
            painter.drawLine(QPointF(cal.right() - 2.0, cal.top()),
                             QPointF(cal.right() - 2.0, cal.top() + 3.0));
            break;
        }
        case LineEdit::FieldButton::Goto: {
            // «Перейти»: два квадрата 6×6 со смещением 3.  У клиента у
            // «Организации» передний 935…940/270…275, задний 938…943/267…272,
            // задний закрывает передний фоном поля.
            const QRect front(cx - 3, cy - 2, 6, 6);
            const QRect back(cx, cy - 5, 6, 6);
            const auto outline = [&](const QRect& box) {
                painter.fillRect(QRect(box.left(), box.top(), box.width(), 1), style::kMuted);
                painter.fillRect(QRect(box.left(), box.bottom(), box.width(), 1), style::kMuted);
                painter.fillRect(QRect(box.left(), box.top(), 1, box.height()), style::kMuted);
                painter.fillRect(QRect(box.right(), box.top(), 1, box.height()), style::kMuted);
            };
            outline(front);
            painter.fillRect(back, style::kFieldBackground);
            outline(back);
            break;
        }
        case LineEdit::FieldButton::Choice:
        case LineEdit::FieldButton::None:
        default: {
            for (int i = 0; i < 3; ++i) {
                painter.drawEllipse(QPointF(cx - 4 + i * 4, cy), 1.2, 1.2);
            }
            break;
        }
        }
    }

    void enterEvent(QEnterEvent*) override {
        hovered_ = true;
        update();
    }

    void leaveEvent(QEvent*) override {
        hovered_ = false;
        pressed_ = false;
        update();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            pressed_ = true;
            update();
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) {
            return;
        }
        const bool pressed = pressed_;
        pressed_ = false;
        update();
        if (pressed && rect().contains(event->position().toPoint()) && onClicked) {
            onClicked();
        }
    }

private:
    LineEdit::FieldButton kind_;
    bool hovered_ = false;
    bool pressed_ = false;
};

/// Общий список выбора для поля списка и поля с кнопкой выбора: белая
/// панель с рамкой #a0a0a0 и синим выделением строки.
void showItemsPopup(QWidget* anchor, const QStringList& items, int currentIndex,
                    const std::function<void(int)>& onSelected) {
    auto* popup = new QFrame(anchor, Qt::Popup);
    popup->setObjectName(QStringLiteral("cfPopup"));
    popup->setFrameShape(QFrame::NoFrame);
    popup->setStyleSheet(QStringLiteral("QFrame#cfPopup { border: 1px solid %1; background: %2; }"
                                        "QListWidget { border: 0px; background: %2; color: %3;"
                                        " outline: 0; }"
                                        "QListWidget::item { padding: 2px 6px; min-height: 18px; }"
                                        "QListWidget::item:selected { background: %4; color: %3; }")
                             .arg(style::kFieldBorder.name(), style::kFieldBackground.name(),
                                  style::kText.name(), style::kSelected.name()));

    auto* list = new QListWidget(popup);
    list->addItems(items);
    list->setFont(style::font());
    list->setCurrentRow(currentIndex);

    auto* layout = new QVBoxLayout(popup);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->addWidget(list);

    const int rowHeight = list->fontMetrics().height() + 8;
    const int rows = static_cast<int>(items.size());
    popup->setFixedWidth(std::max(anchor->width(), 160));
    popup->setFixedHeight(std::min(240, rowHeight * rows + 4));
    popup->move(anchor->mapToGlobal(QPoint(0, anchor->height())));
    popup->setAttribute(Qt::WA_DeleteOnClose);

    QObject::connect(list, &QListWidget::clicked, popup,
                     [popup, onSelected](const QModelIndex& index) {
                         onSelected(index.row());
                         popup->close();
                     });
    popup->show();
}

} // namespace

Label::Label(const QString& text, QWidget* parent) : QLabel(text, parent) {
    setFont(style::font());
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, style::kText);
    setPalette(colors);
}

void Label::setBold(bool bold) {
    setFont(style::font(style::kFontPixels, bold));
}

void Label::setMuted(bool muted) {
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, muted ? style::kMuted : style::kText);
    setPalette(colors);
}

void Label::setLink(bool link) {
    QFont textFont = style::font();
    textFont.setUnderline(link);
    setFont(textFont);
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, link ? style::kLink : style::kText);
    setPalette(colors);
}

void Label::setHeading(bool heading) {
    setFont(style::font(style::kFontPixels, heading));
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, heading ? style::kHeading : style::kText);
    setPalette(colors);
}

void Label::setTextColor(const QColor& color) {
    if (!color.isValid()) {
        return;
    }
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, color);
    setPalette(colors);
}

void Label::setTitle(bool title) {
    setFont(style::font(title ? style::kFontTitlePixels : style::kFontPixels, title));
    QPalette colors = palette();
    colors.setColor(QPalette::WindowText, title ? style::kHeading : style::kText);
    setPalette(colors);
}

FieldRow::FieldRow(const QString& caption, QWidget* field, QWidget* parent)
    : QWidget(parent), field_(field) {
    layout_ = new QHBoxLayout(this);
    layout_->setContentsMargins(0, 0, 0, 0);
    layout_->setSpacing(4);

    caption_ = new Label(caption + QStringLiteral(":"), this);
    // Подпись поля у платформы светлее значения: на снимке клиента 8.3.27 при
    // 100 % ядро «Номер:» и «Организация:» — #4D4D4D, а «Утвержден» и
    // «Торговый дом "Кон» — #333333 (ADR-0158).
    caption_->setMuted(true);
    const bool tallField = field_->minimumHeight() > style::kFieldHeight + 4;
    // В управляемых формах 1С подпись стоит слева от поля и выровнена по
    // левому краю; колонка значений начинается на одной вертикали.
    caption_->setAlignment(Qt::AlignLeft | (tallField ? Qt::AlignTop : Qt::AlignVCenter));
    if (tallField) {
        caption_->setContentsMargins(0, 3, 0, 0);
    }
    caption_->setFixedWidth(120);
    field_->setParent(this);

    layout_->addWidget(caption_);
    layout_->addWidget(field_);
    layout_->addStretch(1);
}

void FieldRow::setCaptionWidth(int width) {
    caption_->setFixedWidth(width);
}

void FieldRow::setFieldExpanding(bool expanding) {
    if (expanding == fieldExpanding_) {
        return;
    }
    fieldExpanding_ = expanding;
    if (expanding) {
        // Свободное место должно уходить полю, а не пружине после него.
        QLayoutItem* spacer = layout_->takeAt(layout_->count() - 1);
        delete spacer;
        field_->setSizePolicy(QSizePolicy::Expanding, field_->sizePolicy().verticalPolicy());
    } else {
        layout_->addStretch(1);
    }
}

int FieldRow::captionNaturalWidth() const {
    // Ширина самой подписи: 4 px до поля добавляет раскладка строки.  У клиента
    // 8.3.27 «от:» (15 px) и поле «Даты» начинаются через 19 px, а подпись
    // колонки — на 4 px шире, чтобы поле стояло на одной вертикали (ADR-0154).
    return caption_->fontMetrics().horizontalAdvance(caption_->text());
}

LineEdit::LineEdit(QWidget* parent) : QLineEdit(parent) {
    setFrame(false);
    setFixedHeight(style::kFieldHeight);
    setFont(style::font());
    setTextMargins(4, 0, 4, 0);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    updatePalette();
    // Fluent-рамка: 4 px радиуса и одна обводка.  Высота остаётся 25 px,
    // поэтому поле не съезжает относительно сетки формы 1С.
    applyFieldStyle();
}

void LineEdit::applyFieldStyle() {
    // Рамку и скругление рисует QSS: своя квадратная обводка поверх неё
    // давала двойной контур и срезала углы.
    const QColor textColor =
        valueColor_.isValid() ? valueColor_ : style::kText;
    setStyleSheet(QStringLiteral("QLineEdit { background: %1; border: 1px solid %2;"
                                 " border-radius: %3px; color: %4; }"
                                 "QLineEdit:focus { border-color: %5; }"
                                 "QLineEdit:read-only { background: %6; }"
                                 "QLineEdit:disabled { background: %6; color: %7; }")
                      .arg(style::kFieldBackground.name(), style::kFieldBorder.name(),
                           QString::number(style::kFieldRadius), textColor.name(),
                           style::kFocus.name(), style::kReadonlyBackground.name(),
                           style::kDisabledText.name()));
}

void LineEdit::setValueColor(const QColor& color) {
    valueColor_ = color;
    applyFieldStyle();
    updatePalette();
}

void LineEdit::setFieldButton(FieldButton button) {
    if (buttonKinds_.size() == 1 && buttonKinds_.front() == button) {
        return;
    }
    setFieldButtons(std::vector<FieldButton>{button});
}

void LineEdit::setFieldButtons(const std::vector<FieldButton>& buttons) {
    for (QWidget* widget : buttons_) {
        widget->deleteLater();
    }
    buttons_.clear();
    buttonKinds_.clear();
    for (FieldButton button : buttons) {
        if (button == FieldButton::None) {
            continue;
        }
        auto* widget = new FieldButtonWidget(button, this);
        // «Перейти» в превью ничего не открывает, у остальных полос есть
        // обработчик списка или календаря.
        if (button != FieldButton::Goto) {
            widget->onClicked = [this] { activateFieldButton(); };
        }
        widget->show();
        buttonKinds_.push_back(button);
        buttons_.push_back(widget);
    }
    positionFieldButtons();
    updateFieldMargins();
    update();
}

void LineEdit::addFieldButton(FieldButton button) {
    if (button == FieldButton::None) {
        return;
    }
    std::vector<FieldButton> buttons = buttonKinds_;
    buttons.push_back(button);
    setFieldButtons(buttons);
}

void LineEdit::setFieldButtonHandler(std::function<void()> handler) {
    buttonHandler_ = std::move(handler);
}

void LineEdit::activateFieldButton() {
    if (buttonHandler_) {
        buttonHandler_();
    }
    onFieldButtonClicked();
}

void LineEdit::onFieldButtonClicked() {}

void LineEdit::updateFieldMargins() {
    // Текст кончается на линии перед первой полосой: у клиента 8.3.27 поле
    // «Статус» 273…454, полоса 434…453, то есть справа 21 px на полосу и
    // линия; у «Организации» при двух полосах — 43 px.
    const int right = buttonKinds_.empty() ? 4 : 21 * int(buttonKinds_.size()) + 1;
    setTextMargins(4, 0, right, 0);
}

void LineEdit::positionFieldButtons() {
    // Полосы стоят справа налево вплотную к правой грани рамки, в порядке
    // перечисления слева направо: у клиента «Организация» 789…949, полосы
    // списка 908…927 и «перейти» 929…948, между ними линия в 1 px.
    const int count = int(buttons_.size());
    for (int i = 0; i < count; ++i) {
        const int left = width() - 21 - 21 * (count - 1 - i);
        buttons_[i]->setGeometry(left, 1, kSegmentWidth, height() - 2);
    }
}

void LineEdit::resizeEvent(QResizeEvent* event) {
    QLineEdit::resizeEvent(event);
    positionFieldButtons();
}

void LineEdit::focusInEvent(QFocusEvent* event) {
    QLineEdit::focusInEvent(event);
    update();
}

void LineEdit::focusOutEvent(QFocusEvent* event) {
    QLineEdit::focusOutEvent(event);
    update();
}

void LineEdit::changeEvent(QEvent* event) {
    QLineEdit::changeEvent(event);
    if (event->type() == QEvent::EnabledChange || event->type() == QEvent::ReadOnlyChange) {
        updatePalette();
    }
}

void LineEdit::updatePalette() {
    QPalette colors = palette();
    if (!isEnabled()) {
        colors.setColor(QPalette::Base, style::kReadonlyBackground);
        colors.setColor(QPalette::Text, style::kDisabledText);
    } else if (isReadOnly()) {
        colors.setColor(QPalette::Base, style::kReadonlyBackground);
        colors.setColor(QPalette::Text, style::kText);
    } else {
        colors.setColor(QPalette::Base, style::kFieldBackground);
        colors.setColor(QPalette::Text, style::kText);
    }
    colors.setColor(QPalette::Highlight, style::kSelected);
    colors.setColor(QPalette::HighlightedText, style::kText);
    colors.setColor(QPalette::PlaceholderText, style::kMuted);
    setPalette(colors);
}

void LineEdit::paintEvent(QPaintEvent* event) {
    // Рамку и скругление рисует QSS: своя квадратная обводка поверх неё
    // давала двойной контур и срезала углы.
    QLineEdit::paintEvent(event);
    if (buttons_.empty()) {
        return;
    }
    // Линия между текстом и первой полосой и между полосами: у клиента
    // 8.3.27 она цвета рамки #A0A0A0 и идёт от верхней грани до нижней
    // (колонки 433 в «Статусе», 907 и 928 в «Организации»).
    QPainter painter(this);
    painter.setPen(style::kFieldBorder);
    const int count = int(buttons_.size());
    for (int i = 0; i < count; ++i) {
        const int x = width() - 22 - 21 * (count - 1 - i);
        painter.drawLine(x, 1, x, height() - 2);
    }
}

TextEdit::TextEdit(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(style::font());
    setFrameShape(QFrame::NoFrame);
    QPalette editorColors = palette();
    editorColors.setColor(QPalette::Base, style::kFieldBackground);
    editorColors.setColor(QPalette::Text, style::kText);
    editorColors.setColor(QPalette::Highlight, style::kSelected);
    editorColors.setColor(QPalette::HighlightedText, style::kText);
    editorColors.setColor(QPalette::PlaceholderText, style::kMuted);
    setPalette(editorColors);
    const QString sheet =
        QStringLiteral("QPlainTextEdit { background: %1; border: 1px solid %2; color: %3;"
                       " border-radius: %4px; padding: 3px; }"
                       "QPlainTextEdit:focus { border-color: %5; }")
            .arg(style::kFieldBackground.name(), style::kFieldBorder.name(), style::kText.name(),
                 QString::number(style::kFieldRadius), style::kFocus.name());
    setStyleSheet(sheet);
}

ComboField::ComboField(QWidget* parent) : LineEdit(parent) {
    setFieldButton(FieldButton::List);
}

void ComboField::setItems(const QStringList& items) {
    items_ = items;
    if (currentIndex_ >= items_.size()) {
        currentIndex_ = -1;
    }
    if (currentIndex_ < 0 && !items_.isEmpty()) {
        setCurrentIndex(0);
    } else {
        setCurrentIndex(currentIndex_);
    }
}

void ComboField::setCurrentIndex(int index) {
    if (index < -1 || index >= items_.size()) {
        index = -1;
    }
    currentIndex_ = index;
    setText(index >= 0 ? items_.at(index) : QString());
}

QString ComboField::currentText() const {
    return currentIndex_ >= 0 && currentIndex_ < items_.size() ? items_.at(currentIndex_)
                                                               : QString();
}

void ComboField::onFieldButtonClicked() {
    if (items_.isEmpty()) {
        return;
    }
    showItemsPopup(this, items_, currentIndex_, [this](int index) {
        setCurrentIndex(index);
        setFocus();
    });
}

ChoiceField::ChoiceField(QWidget* parent) : LineEdit(parent) {
    setFieldButton(FieldButton::Choice);
}

void ChoiceField::setItems(const QStringList& items) {
    items_ = items;
    if (currentIndex_ >= items_.size()) {
        currentIndex_ = -1;
    }
    if (currentIndex_ < 0 && !items_.isEmpty()) {
        setCurrentIndex(0);
    } else {
        setCurrentIndex(currentIndex_);
    }
}

void ChoiceField::setCurrentIndex(int index) {
    if (index < -1 || index >= items_.size()) {
        index = -1;
    }
    currentIndex_ = index;
    setText(index >= 0 ? items_.at(index) : QString());
}

QString ChoiceField::currentText() const {
    return currentIndex_ >= 0 && currentIndex_ < items_.size() ? items_.at(currentIndex_)
                                                               : QString();
}

void ChoiceField::onFieldButtonClicked() {
    if (items_.isEmpty()) {
        return;
    }
    showItemsPopup(this, items_, currentIndex_, [this](int index) {
        setCurrentIndex(index);
        setFocus();
    });
}

DateField::DateField(QWidget* parent) : LineEdit(parent), date_(QDate::currentDate()) {
    setFieldButton(FieldButton::Calendar);
    setDate(date_);
}

void DateField::setDate(const QDate& date) {
    date_ = date;
    setText(date_.isValid() ? date_.toString(QStringLiteral("dd.MM.yyyy")) : QString());
}

void DateField::onFieldButtonClicked() {
    auto* popup = new QFrame(this, Qt::Popup);
    popup->setObjectName(QStringLiteral("cfDatePopup"));
    popup->setFrameShape(QFrame::NoFrame);
    popup->setStyleSheet(
        QStringLiteral("QFrame#cfDatePopup { border: 1px solid %1; background: %2; }"
                       "QCalendarWidget QWidget { background: %2; color: %3; }"
                       "QCalendarWidget QAbstractItemView:enabled { background: %2;"
                       " color: %3; selection-background-color: %4;"
                       " selection-color: %3; }"
                       "QCalendarWidget QAbstractItemView:disabled { color: %6; }"
                       "QCalendarWidget QWidget#qt_calendar_navigationbar"
                       " { background: %5; }"
                       "QCalendarWidget QToolButton { color: %3; background: transparent;"
                       " border: none; }"
                       "QCalendarWidget QSpinBox { color: %3; background: %2;"
                       " selection-background-color: %4; selection-color: %3;"
                       " border: 1px solid %1; }")
            .arg(style::kFieldBorder.name(), style::kFieldBackground.name(), style::kText.name(),
                 style::kSelected.name(), style::kTableHeader.name(),
                 style::kDisabledText.name()));

    auto* calendar = new QCalendarWidget(popup);
    calendar->setFont(style::font(style::kFontSmallPixels));
    QPalette calendarColors = calendar->palette();
    calendarColors.setColor(QPalette::Window, style::kFieldBackground);
    calendarColors.setColor(QPalette::WindowText, style::kText);
    calendarColors.setColor(QPalette::Base, style::kFieldBackground);
    calendarColors.setColor(QPalette::Text, style::kText);
    calendarColors.setColor(QPalette::Button, style::kTableHeader);
    calendarColors.setColor(QPalette::ButtonText, style::kText);
    calendarColors.setColor(QPalette::Highlight, style::kSelected);
    calendarColors.setColor(QPalette::HighlightedText, style::kText);
    calendarColors.setColor(QPalette::Disabled, QPalette::Text, style::kDisabledText);
    calendar->setPalette(calendarColors);
    calendar->setGridVisible(false);
    calendar->setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
    calendar->setSelectedDate(date_);

    auto* layout = new QVBoxLayout(popup);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addWidget(calendar);

    popup->setFixedSize(calendar->sizeHint() + QSize(8, 8));
    popup->move(mapToGlobal(QPoint(0, height())));
    popup->setAttribute(Qt::WA_DeleteOnClose);

    QObject::connect(calendar, &QCalendarWidget::clicked, popup, [this, popup](const QDate& date) {
        setDate(date);
        popup->close();
        setFocus();
    });
    popup->show();
}

CheckBox::CheckBox(const QString& text, QWidget* parent) : QAbstractButton(parent) {
    setText(text);
    setCheckable(true);
    setFont(style::font());
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize CheckBox::sizeHint() const {
    const QFontMetrics metrics(font());
    return QSize(style::kCheckSize + 6 + metrics.horizontalAdvance(text()) + 2, 17);
}

QSize CheckBox::minimumSizeHint() const {
    return sizeHint();
}

void CheckBox::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const int top = (height() - style::kCheckSize) / 2;
    const QRectF box(0.5, top + 0.5, style::kCheckSize - 1, style::kCheckSize - 1);
    const bool checked = isChecked();
    if (style::platformChecks()) {
        // Флажок платформы: белая коробка 15×15 с рамкой #A0A0A0 и зелёная
        // галочка #009646, чьё длинное плечо выходит за верхний правый угол
        // (снимок клиента 8.3.27 при 100 %: коробка 789..803 по x и 363..377
        // по y, галочка — 791..805 и 362..373, ADR-0151).  Прежняя заливка
        // акцентом — вид Fluent, у платформы её нет.
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(isEnabled() ? style::kFieldBorder : style::kButtonDisabledBorder);
        painter.setBrush(isEnabled() ? style::kFieldBackground : style::kReadonlyBackground);
        painter.drawRect(box);
        if (checked && isEnabled()) {
            QPen checkPen(style::checkMark(), 2.2);
            checkPen.setCapStyle(Qt::RoundCap);
            checkPen.setJoinStyle(Qt::RoundJoin);
            painter.setPen(checkPen);
            QPainterPath check;
            check.moveTo(box.left() + 2.2, box.top() + 7.0);
            check.lineTo(box.left() + 5.4, box.top() + 10.2);
            check.lineTo(box.right() + 2.2, box.top() - 2.2);
            painter.drawPath(check);
        }
    } else if (checked && isEnabled()) {
        // Fluent: отмеченный флажок заливается акцентом, галочка — цветом,
        // контрастным к заливке.  Размер 15×15 не меняется.
        painter.setPen(style::kFocus);
        painter.setBrush(style::kFocus);
        painter.drawRoundedRect(box, style::kCheckRadius, style::kCheckRadius);
        QPen checkPen(style::kPrimaryText, 2.0);
        checkPen.setCapStyle(Qt::RoundCap);
        checkPen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(checkPen);
        QPainterPath check;
        check.moveTo(box.left() + 3.2, box.top() + 7.8);
        check.lineTo(box.left() + 6.0, box.top() + 10.6);
        check.lineTo(box.left() + 11.5, box.top() + 4.0);
        painter.drawPath(check);
    } else {
        painter.setPen(isEnabled() ? style::kFieldBorder : style::kButtonDisabledBorder);
        painter.setBrush(isEnabled() ? style::kFieldBackground : style::kReadonlyBackground);
        painter.drawRoundedRect(box, style::kCheckRadius, style::kCheckRadius);
    }

    painter.setPen(isEnabled() ? style::kText : style::kDisabledText);
    painter.setFont(font());
    const QRect textRect(style::kCheckSize + 6, 0, width() - style::kCheckSize - 6, height());
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, text());
}

RadioButton::RadioButton(const QString& text, QWidget* parent) : QAbstractButton(parent) {
    setText(text);
    setCheckable(true);
    setAutoExclusive(true);
    setFont(style::font());
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize RadioButton::sizeHint() const {
    const QFontMetrics metrics(font());
    return QSize(style::kCheckSize + 6 + metrics.horizontalAdvance(text()) + 2, 17);
}

QSize RadioButton::minimumSizeHint() const {
    return sizeHint();
}

void RadioButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const int top = (height() - style::kCheckSize) / 2;
    const QRectF circle(0.5, top + 0.5, style::kCheckSize - 1, style::kCheckSize - 1);
    // Ободок переключателя серый (#A0A0A0 на снимке клиента 8.3.27 при 100 %)
    // и в отмеченном состоянии: платформа красит только точку внутри, а не
    // кольцо.  Точка — 6 px зелёного #009646 (замер: 329..333 по x, 368..372
    // по y внутри кольца 324..337, ADR-0151).
    painter.setPen(isEnabled() ? style::kFieldBorder : style::kButtonDisabledBorder);
    painter.setBrush(isEnabled() ? style::kFieldBackground : style::kReadonlyBackground);
    painter.drawEllipse(circle);
    if (isChecked()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(isEnabled() ? style::checkMark() : style::kDisabledText);
        painter.drawEllipse(circle.center(), 3.0, 3.0);
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(isEnabled() ? style::kText : style::kDisabledText);
    painter.setFont(font());
    const QRect textRect(style::kCheckSize + 6, 0, width() - style::kCheckSize - 6, height());
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, text());
}

} // namespace v8::formui
