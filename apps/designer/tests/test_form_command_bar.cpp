// Панель команд и лента закладок формы: метрики окна платформы.
//
// Сверка ведётся по снимку окна 1С 8.3.27 с формой «АвансовыйОтчет»
// (ADR-0145, ADR-0146): панель команд — белая полоса листа с линией снизу,
// кнопки с полями подписи по 12 px; подпись открытой закладки садится на
// 1 px выше подписи соседних.  Проверки не зависят от конкретного шрифта:
// ожидаемые ширины считаются теми же QFontMetrics, что и в коде.

#include <QCoreApplication>
#include <QFontMetrics>
#include <QImage>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdlib>

#include "formui/form_buttons.h"
#include "formui/form_containers.h"
#include "formui/form_style.h"
#include "formui/form_theme.h"

#include "test_framework.h"

namespace {

/// Гамма «1С» и светлая половина на время проверки: панель и закладки
/// сверены со снимком её окна, а снимок сделан в светлом оформлении.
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

private:
    QString previous_;
    v8::formui::Appearance previousAppearance_ = v8::formui::Appearance::Light;
};

QImage render(QWidget& widget) {
    QImage image(widget.size(), QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    widget.render(&image);
    return image;
}

int advance(const v8::formui::Button& button, bool bold) {
    QFont font = button.font();
    if (bold) {
        font.setWeight(QFont::DemiBold);
    }
    return QFontMetrics(font).horizontalAdvance(button.text());
}

/// Первая строка с «чернилами» в колонках `x0..x1`: пиксель, отличный от
/// поверхности ленты больше чем на порог сглаживания.
int inkTop(const QImage& image, int x0, int x1, int y0, int y1) {
    const QColor sheet = v8::formui::style::pageBackground();
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (std::abs(pixel.red() - sheet.red()) > 40 ||
                std::abs(pixel.green() - sheet.green()) > 40 ||
                std::abs(pixel.blue() - sheet.blue()) > 40) {
                return y;
            }
        }
    }
    return -1;
}

} // namespace

V8_TEST(form_command_bar_is_page_sheet_strip) {
    ThemeGuard guard;
    v8::formui::CommandBar bar;
    bar.resize(320, v8::formui::style::kCommandBarHeight);
    CHECK_EQ(bar.height(), v8::formui::style::kCommandBarHeight);

    const QImage image = render(bar);
    // У платформы панель закрашена цветом листа страницы: у гаммы «1С» это
    // белый #FFFFFF, а не фон формы #F3F3F3.
    CHECK(image.pixelColor(160, 0) == v8::formui::style::pageBackground());
    CHECK(image.pixelColor(160, bar.height() / 2) == v8::formui::style::pageBackground());
    // Снизу панель отделена одной линией — линией формы.
    CHECK(image.pixelColor(160, bar.height() - 1) == v8::formui::style::kBorder);
}

V8_TEST(form_command_bar_buttons_sit_on_panel_edges) {
    ThemeGuard guard;
    // Панель живёт в раскладке формы, поэтому проверяется в такой же оболочке:
    // окно → обладатель панели → панель → кнопка.
    QWidget outer;
    outer.resize(400, 80);
    auto* outerLayout = new QVBoxLayout(&outer);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    auto* host = new QWidget(&outer);
    outerLayout->addWidget(host);
    auto* hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new v8::formui::CommandBar(host);
    hostLayout->addWidget(bar);
    auto* primary = new v8::formui::Button(QStringLiteral("Провести и закрыть"), bar);
    primary->setKind(v8::formui::Button::Kind::Primary);
    primary->setPadding(12);
    bar->addButton(primary, false);
    // Кнопки панели прижаты влево: у формы справа от них стоит растяжение
    // («Еще», «?»), и без него раскладка раздаёт свободное место иначе.
    bar->addStretch();
    outer.show();
    QCoreApplication::processEvents();

    // Поля панели: 3 px слева и 1 px сверху, иначе кнопки не встают на места
    // платформы (у окна 1С кнопка по умолчанию идёт от x=19 при панели от
    // x=16 и от y=13 при панели от y=12).
    CHECK_EQ(primary->x(), 3);
    CHECK_EQ(primary->y(), 1);
    // Ширина: полужирная подпись плюс поля по 12 px — 151 px у платформы.
    CHECK_EQ(primary->width(), advance(*primary, true) + 24);
}

V8_TEST(form_command_bar_label_padding_is_twelve) {
    ThemeGuard guard;
    v8::formui::Button button(QStringLiteral("Создать на основании"));
    button.setPadding(12);
    button.setDropDown(true);
    // Подпись, поля по 12 px и место под стрелку подменю: 170 px у платформы.
    CHECK_EQ(button.sizeHint().width(), advance(button, false) + 24 + 12);

    v8::formui::Button plain(QStringLiteral("ЕДО"));
    plain.setPadding(12);
    CHECK_EQ(plain.sizeHint().width(), advance(plain, false) + 24);
}

V8_TEST(form_page_tab_caption_sits_one_pixel_higher_when_open) {
    ThemeGuard guard;
    v8::formui::TabBar bar;
    bar.addTab(QStringLiteral("Основное"));
    bar.addTab(QStringLiteral("Закупки"));
    bar.resize(400, v8::formui::style::kTabHeight);
    bar.setCurrentIndex(0);

    // Ячейка закладки — подпись полужирным плюс 28 px (по 14 px на сторону).
    const QFontMetrics bold(v8::formui::style::font(v8::formui::style::kFontPixels, true));
    CHECK_EQ(bar.tabRect(0).width(), bold.horizontalAdvance(QStringLiteral("Основное")) + 28);
    CHECK_EQ(bar.tabRect(1).width(), bold.horizontalAdvance(QStringLiteral("Закупки")) + 28);

    const QImage image = render(bar);
    const QRect open = bar.tabRect(0);
    const QRect closed = bar.tabRect(1);
    // Строки над акцентной полосой (последние 2 px ячейки) — только подпись.
    const int openTop = inkTop(image, open.left() + 4, open.right() - 4, 0, bar.height() - 4);
    const int closedTop = inkTop(image, closed.left() + 4, closed.right() - 4, 0, bar.height() - 4);
    CHECK(openTop >= 0);
    CHECK(closedTop >= 0);
    // У платформы капитель открытой закладки на 1 px выше соседних: 97…105
    // против 98…106 при одной высоте капители.
    CHECK_EQ(closedTop - openTop, 1);
}
