// Флажок и переключатель платформы 1С.
//
// Сверка ведётся по снимку окна клиента 1С 8.3.27 при 100 % (форма
// «АвансовыйОтчет», ADR-0151): ободок переключателя — серая рамка поля
// #A0A0A0 и в отмеченном состоянии, зелёная только точка #009646; флажок —
// белая коробка 15×15 с той же рамкой и зелёная галочка, чьё длинное плечо
// выходит за верхний правый угол коробки.  Прежние кольцо и заливка акцентом
// были сняты не с платформы.

#include <QAbstractButton>
#include <QColor>
#include <QImage>
#include <QString>

#include "formui/form_fields.h"
#include "formui/form_style.h"
#include "formui/form_theme.h"

#include "test_framework.h"

namespace {

/// Гамма «1С» в светлом оформлении на время проверки: образцы сняты с её
/// окна при 100 %.
class ThemeGuard {
public:
    ThemeGuard() {
        previous_ = v8::formui::currentTheme().id;
        previousAppearance_ = v8::formui::appearance();
        v8::formui::setTheme(QStringLiteral("1c"));
        v8::formui::setAppearance(v8::formui::Appearance::Light);
    }
    ~ThemeGuard() {
        v8::formui::setAppearance(previousAppearance_);
        v8::formui::setTheme(previous_);
    }
    ThemeGuard(const ThemeGuard&) = delete;
    ThemeGuard& operator=(const ThemeGuard&) = delete;

private:
    QString previous_;
    v8::formui::Appearance previousAppearance_ = v8::formui::Appearance::Light;
};

QImage render(QAbstractButton& button) {
    button.resize(button.sizeHint());
    return button.grab().toImage().convertToFormat(QImage::Format_ARGB32);
}

int topOfGlyph(const QImage& image) {
    return (image.height() - v8::formui::style::kCheckSize) / 2;
}

/// Пиксель в пределах допуска: сглаживание смешивает рамку с фоном.
bool nearColor(const QColor& actual, const QColor& expected, int tolerance) {
    return std::abs(actual.red() - expected.red()) <= tolerance &&
           std::abs(actual.green() - expected.green()) <= tolerance &&
           std::abs(actual.blue() - expected.blue()) <= tolerance;
}

/// Зелёные пиксели отметки: у платформы зелёный канал заметно выше красного,
/// а рамка и текст — серые и чёрные.
int countMarkPixels(const QImage& image, int fromY, int toY) {
    int count = 0;
    for (int y = std::max(0, fromY); y < std::min(image.height(), toY); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (pixel.green() - pixel.red() > 40 && pixel.green() - pixel.blue() > 40) {
                ++count;
            }
        }
    }
    return count;
}

bool hasColor(const QImage& image, const QColor& expected, int tolerance) {
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (nearColor(image.pixelColor(x, y), expected, tolerance)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

V8_TEST(form_radio_ring_is_platform_gray_when_checked) {
    ThemeGuard guard;
    v8::formui::RadioButton checked(QStringLiteral("Мультивалютный"));
    checked.setChecked(true);
    const QImage image = render(checked);
    const int top = topOfGlyph(image);

    // Точка внутри кольца — зелёная отметка платформы #009646 (замер клиента:
    // точка 329..333 × 368..372 внутри кольца 324..337).
    CHECK_EQ(image.pixelColor(7, top + 7).name(), v8::formui::style::checkMark().name());
    CHECK_EQ(v8::formui::style::checkMark().name(), QStringLiteral("#009646"));

    // Ободок кольца — серая рамка поля, а не зелёная: платформа красит только
    // точку.  Самый левый пиксель кольца смешан с белым сглаживанием, поэтому
    // сверяется «серость», а не точный цвет.
    const QColor ring = image.pixelColor(0, top + 7);
    CHECK(ring.red() >= 140 && ring.red() <= 235);
    CHECK(std::abs(ring.red() - ring.green()) <= 8);
    CHECK(std::abs(ring.green() - ring.blue()) <= 8);

    // Зелёные пиксели есть только в области точки: кольцо целиком серое.
    CHECK_EQ(countMarkPixels(image, 0, top + 4), 0);
    CHECK(countMarkPixels(image, top + 5, top + 10) > 0);
}

V8_TEST(form_radio_unchecked_is_hollow) {
    ThemeGuard guard;
    v8::formui::RadioButton empty(QStringLiteral("Одна валюта"));
    const QImage image = render(empty);
    const int top = topOfGlyph(image);

    CHECK_EQ(image.pixelColor(7, top + 7), v8::formui::style::kFieldBackground);
    CHECK_EQ(countMarkPixels(image, 0, image.height()), 0);
}

V8_TEST(form_checkbox_draws_platform_check_over_box) {
    ThemeGuard guard;
    v8::formui::CheckBox checked;
    checked.setChecked(true);
    const QImage image = render(checked);
    const int top = topOfGlyph(image);

    // Коробка — белая с серой рамкой #A0A0A0, как у платформы.  Углы внутри
    // коробки остаются белыми: галочка идёт по центру и выходит за верхний
    // правый угол, а не заливает коробку.
    CHECK(nearColor(image.pixelColor(0, top + 7), v8::formui::style::kFieldBorder, 4));
    CHECK_EQ(image.pixelColor(2, top + 2), v8::formui::style::kFieldBackground);
    CHECK_EQ(image.pixelColor(2, top + 12), v8::formui::style::kFieldBackground);

    // Галочка зелёная и выходит за верхнюю грань коробки: у платформы плечо
    // галочки длиннее коробки (замер клиента: коробка 789..803 × 363..377,
    // галочка 791..805 × 362..373).
    CHECK(countMarkPixels(image, 0, top) > 0);
    CHECK(countMarkPixels(image, top, top + 12) > 0);

    // Заливки акцентом (вид Fluent) у гаммы «1С» больше нет.
    CHECK(!hasColor(image, v8::formui::style::kFocus, 6));
}

V8_TEST(form_checkbox_unchecked_is_empty_platform_box) {
    ThemeGuard guard;
    v8::formui::CheckBox empty;
    const QImage image = render(empty);
    const int top = topOfGlyph(image);

    CHECK(nearColor(image.pixelColor(0, top + 7), v8::formui::style::kFieldBorder, 4));
    CHECK_EQ(image.pixelColor(7, top + 7), v8::formui::style::kFieldBackground);
    CHECK_EQ(countMarkPixels(image, 0, image.height()), 0);
}

V8_TEST(form_checkbox_other_themes_keep_fluent_fill) {
    ThemeGuard guard;
    QString other = QStringLiteral("1c");
    for (const v8::formui::Theme& theme : v8::formui::themes()) {
        if (theme.id != QStringLiteral("1c")) {
            other = theme.id;
            break;
        }
    }
    CHECK(v8::formui::setTheme(other));

    v8::formui::CheckBox checked;
    checked.setChecked(true);
    const QImage image = render(checked);

    // Не платформенная гамма: флажок заливается акцентом, зелёной галочки
    // платформы нет.
    CHECK(hasColor(image, v8::formui::style::kFocus, 6));
    CHECK_EQ(countMarkPixels(image, 0, image.height()), 0);
}
