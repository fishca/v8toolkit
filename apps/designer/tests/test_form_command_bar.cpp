// Панель команд и лента закладок формы: метрики окна платформы.
//
// Сверка ведётся по снимку клиентской области окна 1С 8.3.27 при 100 % с
// формой «АвансовыйОтчет» (ADR-0148): панель команд — белая полоса листа с
// линией снизу, кнопки с полями подписи по 12 px; закладка страницы — коробка
// с рамкой, неоткрытая залита #EBEBEB, открытая — листом страницы, подписи
// всех закладок стоят на одной строке.  Проверки не зависят от конкретного
// шрифта: ожидаемые ширины считаются теми же QFontMetrics, что и в коде.

#include <QCoreApplication>
#include <QFontMetrics>
#include <QHeaderView>
#include <QImage>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdlib>
#include <vector>

#include "formui/form_buttons.h"
#include "formui/form_containers.h"
#include "formui/form_style.h"
#include "formui/form_table.h"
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
    primary->setPadding(15);
    bar->addButton(primary, false);
    // Кнопки панели прижаты влево: у формы справа от них стоит растяжение
    // («Еще», «?»), и без него раскладка раздаёт свободное место иначе.
    bar->addStretch();
    outer.show();
    QCoreApplication::processEvents();

    // Поля панели: 0 px слева и 1 px сверху — кнопки стоят вплотную к кромке
    // листа, как у клиента: кнопка по умолчанию занимает 224…385 при листе с
    // 224, а «?» кончается на 960 при кромке 960 (ADR-0163).  Прежние 3 px
    // брались из собственного превью.
    CHECK_EQ(primary->x(), 0);
    CHECK_EQ(primary->y(), 1);
    // Ширина: полужирная подпись плюс поля по 15 px — 161 px у платформы
    // (ADR-0164).
    CHECK_EQ(primary->width(), advance(*primary, true) + 30);
}

V8_TEST(form_command_bar_label_padding_by_kind) {
    ThemeGuard guard;
    // Поля подписи кнопки платформа берёт по виду кнопки.  Замер рамок клиента
    // 8.3.27 при 100 %: «Провести и закрыть» 224…385 (161 px) при подписи 131 —
    // поля по 15; «Еще» 861…921 (61) при подписи 27 и стрелке подменю — поля по
    // 11; «ЭДО» 584…660 (77) и «Печать» 670…760 (91) при 29 и 43 — поля по 8
    // плюс пиктограмма 16 и зазор 4 (ADR-0164).
    v8::formui::Button primary(QStringLiteral("Провести и закрыть"));
    primary.setKind(v8::formui::Button::Kind::Primary);
    primary.setPadding(15);
    CHECK_EQ(primary.sizeHint().width(), advance(primary, true) + 30);

    v8::formui::Button more(QStringLiteral("Еще"));
    more.setPadding(11);
    more.setDropDown(true);
    CHECK_EQ(more.sizeHint().width(), advance(more, false) + 22 + 12);

    v8::formui::Button edo(QStringLiteral("ЭДО"));
    edo.setPadding(8);
    edo.setDropDown(true);
    edo.setGlyph(v8::formui::Glyph::Edo);
    CHECK_EQ(edo.sizeHint().width(), advance(edo, false) + 16 + 16 + 4 + 12);

    v8::formui::Button plain(QStringLiteral("ЕДО"));
    plain.setPadding(12);
    CHECK_EQ(plain.sizeHint().width(), advance(plain, false) + 24);
}

V8_TEST(form_command_bar_spacing_matches_client) {
    // Зазор между кнопками панели — 9 px: в окне платформы 8.3.27 при 100 %
    // «Добавить» занимает 238…315, «Добавить билет» — 331…445, то есть между
    // рамками 9 px (ADR-0150).  Прежние 3 px брались из собственного превью.
    ThemeGuard guard;
    QWidget outer;
    outer.resize(600, 60);
    auto* outerLayout = new QVBoxLayout(&outer);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new v8::formui::CommandBar(&outer);
    outerLayout->addWidget(bar);
    auto* first = new v8::formui::Button(QStringLiteral("Добавить"), bar);
    first->setMinimumWidth(78);
    first->setMaximumWidth(78);
    bar->addButton(first, false);
    auto* second = new v8::formui::Button(QStringLiteral("Добавить билет"), bar);
    second->setMinimumWidth(115);
    second->setMaximumWidth(115);
    bar->addButton(second, false);
    bar->addStretch();
    outer.show();
    QCoreApplication::processEvents();

    CHECK_EQ(second->x() - (first->x() + first->width()), 9);
}

V8_TEST(form_command_bar_overflow_goes_to_more) {
    // Панель не помещается — последние команды уходят в «Еще», как у платформы
    // в узком окне (ADR-0150).  Панель при этом не задаёт ширину формы: её
    // минимум — первая команда с хвостом.
    ThemeGuard guard;
    QWidget outer;
    outer.resize(400, 60);
    auto* outerLayout = new QVBoxLayout(&outer);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new v8::formui::CommandBar(&outer);
    outerLayout->addWidget(bar);
    std::vector<v8::formui::Button*> commands;
    for (int index = 0; index < 6; ++index) {
        auto* button = new v8::formui::Button(QStringLiteral("Команда %1").arg(index), bar);
        button->setMinimumWidth(100);
        button->setMaximumWidth(100);
        bar->addButton(button, false);
        commands.push_back(button);
    }
    bar->addStretch();
    auto* more = new v8::formui::Button(QStringLiteral("Еще"), bar);
    more->setMinimumWidth(58);
    bar->addButton(more, false);
    bar->setOverflowButton(more);
    outer.show();
    QCoreApplication::processEvents();

    // Первая команда остаётся всегда, «Еще» тоже.
    CHECK(!commands.front()->isHidden());
    CHECK(!more->isHidden());
    const QStringList hidden = bar->overflowTitles();
    CHECK(!hidden.isEmpty());
    CHECK_EQ(hidden.size(), 6 - 3);
    // Спрятан именно хвост: если команда скрыта, то и все следующие за ней.
    bool seenHidden = false;
    for (v8::formui::Button* command : commands) {
        if (command->isHidden()) {
            seenHidden = true;
        } else {
            CHECK(!seenHidden);
        }
    }
    // Минимум панели — первая команда плюс «Еще» с зазорами, а не все шесть
    // кнопок: иначе панель задавала бы ширину формы (1590 px вместо 1007).
    CHECK(bar->minimumSizeHint().width() < 6 * 100);

    // Широкая панель возвращает команды на место.
    outer.resize(1200, 60);
    QCoreApplication::processEvents();
    CHECK(bar->overflowTitles().isEmpty());
    for (v8::formui::Button* command : commands) {
        CHECK(!command->isHidden());
    }
}

V8_TEST(form_button_face_is_platform_gradient) {
    // Кнопка 1С выпуклая: лицо — градиент, верхняя половина белая, низ уходит в
    // #ECECEC, нижняя грань темнее верхней.  Плоская заливка была снята с
    // собственного превью, а не с платформы (ADR-0147, ADR-0148); на снимке
    // окна 8.3.27 при 100 % кнопка «Добавить билет» занимает 260..285:
    // строка 261 #B2B2B2, 262..273 #FFFFFF, 274..284 спад до #ECECEC,
    // 285 #9B9B9B.
    ThemeGuard guard;
    v8::formui::Button button;
    button.resize(120, v8::formui::style::kButtonHeight);

    const QImage image = render(button);
    const int middle = button.width() / 2;
    const int last = button.height() - 1;

    // Верхняя и нижняя грани — разные цвета: платформа рисует нижнюю темнее.
    CHECK_EQ(image.pixelColor(middle, 0).name(), v8::formui::style::kButtonBorder.name());
    CHECK_EQ(image.pixelColor(middle, last).name(),
             v8::formui::style::kButtonBorderBottom.name());

    // Верхняя половина лица белая, нижняя — спад к цвету нижней грани.
    const QColor topFace = image.pixelColor(middle, 2);
    const QColor quarter = image.pixelColor(middle, button.height() / 4);
    const QColor threeQuarters = image.pixelColor(middle, button.height() * 3 / 4);
    const QColor bottomFace = image.pixelColor(middle, last - 1);
    CHECK_EQ(topFace.name(), v8::formui::style::kFieldBackground.name());
    CHECK_EQ(quarter.name(), v8::formui::style::kFieldBackground.name());
    CHECK(threeQuarters.lightness() < quarter.lightness());
    CHECK(bottomFace.lightness() < threeQuarters.lightness());
    // Низ лица доходит до цвета palette.buttonFaceBottom (#ECECEC).
    CHECK(std::abs(bottomFace.red() - v8::formui::style::kButtonFaceBottom.red()) <= 2);
    CHECK(std::abs(bottomFace.blue() - v8::formui::style::kButtonFaceBottom.blue()) <= 2);

    // Радиус 3 px: угол кнопки срезан на 2–3 px, как у платформы.  Значение
    // читается через переменную, иначе сравнение двух констант вырождается в
    // постоянное условие.
    qreal radius = v8::formui::style::kButtonRadius;
    CHECK_EQ(radius, 3.0);
    const QColor corner = image.pixelColor(0, 0);
    CHECK(corner.name() != v8::formui::style::kButtonBorder.name());
}

V8_TEST(form_table_row_height_matches_client) {
    // Строка таблицы с данными у платформы 26 px: на снимке окна 8.3.27 при
    // 100 % строка «Расходы» занимает 359..384, под ней 1 px #E6E6E6.  Прежние
    // 20 px были сняты с собственного превью (ADR-0147, ADR-0148).
    ThemeGuard guard;
    v8::formui::Table table;
    // Ожидание читается из самого виджета: так проверка не вырождается в
    // сравнение одной константы с другой.
    CHECK_EQ(table.verticalHeader()->defaultSectionSize(), 26);
}

V8_TEST(form_page_tabs_are_boxes_with_white_open_tab) {
    ThemeGuard guard;
    v8::formui::TabBar bar;
    bar.addTab(QStringLiteral("Основное"));
    bar.addTab(QStringLiteral("Закупки"));
    bar.resize(400, v8::formui::style::kTabHeight);
    bar.setCurrentIndex(1);

    // Ячейка закладки — подпись обычным начертанием плюс 22 px (по 11 px на
    // сторону): у клиента «Основное» занимает 80 px при подписи 57 px
    // (столбцы 225..304), а «Закупки» — 69 px при подписи 47 (305..373).
    // Кегль подписи ленты — интерфейсные 12 px, а не шрифт полей 13 px
    // (ADR-0162).
    const QFontMetrics regular(v8::formui::style::font(v8::formui::style::kTabFontPixels));
    CHECK_EQ(bar.tabRect(0).width(), regular.horizontalAdvance(QStringLiteral("Основное")) + 22);
    CHECK_EQ(bar.tabRect(1).width(), regular.horizontalAdvance(QStringLiteral("Закупки")) + 22);

    const QImage image = render(bar);
    const QRect open = bar.tabRect(1);
    const QRect closed = bar.tabRect(0);

    // Стык закладок — одна строка рамки: у клиента рамка принадлежит левой
    // закладке (304, 373, 467…), а верхняя линия идёт кусками по 225..303,
    // 305..372.  Превью рисовало рамку каждой закладки, и стык выходил 2 px.
    const int seamRow = bar.height() - 4;
    int seam = 0;
    for (int x = closed.right() - 1; x <= open.left() + 1; ++x) {
        if (image.pixelColor(x, seamRow) == v8::formui::style::kTabBorder) {
            ++seam;
        }
    }
    CHECK_EQ(seam, 1);
    // В строке верхней линии столбец стыка остаётся фоном: у клиента там
    // (250, 250, 250), а не цвет рамки.
    CHECK(image.pixelColor(closed.right(), 0) != v8::formui::style::kTabBorder);

    // Открытая закладка залита листом страницы, соседние — цветом ленты: у
    // окна платформы 8.3.27 это #FFFFFF и #EBEBEB (ADR-0148).
    const QColor openFill = image.pixelColor(open.left() + open.width() / 2, open.top() + 3);
    const QColor closedFill = image.pixelColor(closed.left() + closed.width() / 2, closed.top() + 3);
    CHECK_EQ(openFill.name(), v8::formui::style::pageBackground().name());
    CHECK_EQ(closedFill.name(), v8::formui::style::kTabBackground.name());

    // Подписи обеих закладок на одной строке: у клиента чернила подписи
    // начинаются на восьмой строке ленты у всех закладок, полужирного
    // начертания и полутонов у открытой закладки нет.  Строка верхней линии
    // и рамки из замера исключены: их цвет отличается от листа сильнее
    // чернил, и проверка выродилась бы в «0 == 0».
    const int inkFrom = 2;
    const int inkTo = bar.height() - 2;
    const int openTop = inkTop(image, open.left() + 4, open.right() - 4, inkFrom, inkTo);
    const int closedTop = inkTop(image, closed.left() + 4, closed.right() - 4, inkFrom, inkTo);
    CHECK(openTop > inkFrom);
    CHECK(closedTop > inkFrom);
    CHECK_EQ(closedTop, openTop);
}
