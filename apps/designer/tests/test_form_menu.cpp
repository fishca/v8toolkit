// Выпадающее меню команд 1С: состав и метрики.
//
// Сверка ведётся по снимку меню «Еще» панели списка формы списка авансовых
// отчётов в окне клиента 8.3.27 при 100 % (ADR-0204, ADR-0212): меню 390×781,
// 25 пунктов и 7 разделителей, строки по 30 px, подпись с 46 px, сочетание
// клавиш серым справа за 31 px, треугольник подменю за 15 px, подсветка первой
// строки #FACC1F.  Проверки не зависят от конкретного шрифта: ширины считаются
// теми же QFontMetrics, что и в коде.

#include <QCoreApplication>
#include <QFontMetrics>
#include <QImage>
#include <QVBoxLayout>
#include <QWidget>

#include <cstdlib>
#include <vector>

#include "formui/form_buttons.h"
#include "formui/form_containers.h"
#include "formui/form_menu.h"
#include "formui/form_style.h"
#include "formui/form_theme.h"

#include "test_framework.h"

namespace {

/// Гамма «1С» и светлая половина на время проверки: снимок меню сделан в
/// светлом оформлении платформы.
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

int countKind(const std::vector<v8::formui::MenuItem>& items,
              bool v8::formui::MenuItem::*field) {
    int count = 0;
    for (const v8::formui::MenuItem& item : items) {
        if (item.*field) {
            ++count;
        }
    }
    return count;
}

} // namespace

V8_TEST(form_menu_standard_panel_commands_follow_client_menu) {
    // Состав меню «Еще» панели списка — снимок окна клиента 8.3.27 при 100 %
    // (ADR-0204, ADR-0212): платформа перечисляет весь набор стандартных
    // команд, а не только спрятанные: в записи формы этих кнопок нет, их
    // достраивает панель списка.
    const std::vector<v8::formui::MenuItem> items =
        v8::formui::standardPanelMenuItems();
    CHECK_EQ(items.size(), 25);
    CHECK_EQ(items.front().title, QStringLiteral("Создать"));
    CHECK_EQ(items.front().shortcut, QStringLiteral("Ins"));
    CHECK_EQ(items.back().title, QStringLiteral("Справка"));
    CHECK_EQ(items.back().shortcut, QStringLiteral("F1"));

    // Порядок пунктов — как в меню платформы, а не по алфавиту.
    CHECK_EQ(items[4].title, QStringLiteral("Обновить"));
    CHECK_EQ(items[4].shortcut, QStringLiteral("F5"));
    CHECK_EQ(items[5].title, QStringLiteral("Установить период…"));
    CHECK_EQ(items[6].title, QStringLiteral("Провести"));
    CHECK_EQ(items[7].title, QStringLiteral("Отменить проведение"));
    CHECK_EQ(items[8].title,
             QStringLiteral("Найти: Сейчас нет текущего значения для поиска"));
    CHECK_EQ(items[8].shortcut, QStringLiteral("Ctrl+Alt+F"));
    CHECK_EQ(items[10].title, QStringLiteral("Отменить поиск"));
    CHECK_EQ(items[17].title, QStringLiteral("Создать на основании"));
    CHECK_EQ(items[18].title, QStringLiteral("Дополнительные сведения"));
    CHECK_EQ(items[22].title, QStringLiteral("Органайзер"));

    // Разделители групп: после «Обновить», «Установить период…», «Отменить
    // проведение», «Получить ссылку…», «Установить стандартные настройки»,
    // «Создать на основании», «Дополнительные сведения» — семь линий.
    CHECK_EQ(countKind(items, &v8::formui::MenuItem::separatorBefore), 7);
    CHECK(items[5].separatorBefore);
    CHECK(items[6].separatorBefore);
    CHECK(items[8].separatorBefore);
    CHECK(items[12].separatorBefore);
    CHECK(items[16].separatorBefore);
    CHECK(items[19].separatorBefore);
    CHECK(!items[1].separatorBefore);

    // Подменю раскрывают шесть пунктов: «Создать на основании», «ЭДО»,
    // «Печать», «Отчеты», «Органайзер», «Управление поиском».
    CHECK_EQ(countKind(items, &v8::formui::MenuItem::submenu), 6);
    CHECK(items[17].submenu);
    CHECK(items[23].submenu);

    // «Отменить поиск» у клиента выключен, пока поиск не задан.
    int disabled = 0;
    for (const v8::formui::MenuItem& item : items) {
        if (!item.enabled) {
            ++disabled;
            CHECK_EQ(item.title, QStringLiteral("Отменить поиск"));
        }
    }
    CHECK_EQ(disabled, 1);

    // Пиктограммы есть у большинства пунктов: пункты без значка палитры
    // остаются с пустой колонкой, как у платформы для рисунков, которых у нас
    // нет.
    CHECK(items[0].glyph == v8::formui::Glyph::Create);
    CHECK(items[1].glyph == v8::formui::Glyph::Copy);
    CHECK(items[3].glyph == v8::formui::Glyph::Delete);
    CHECK(items[6].glyph == v8::formui::Glyph::Post);
    CHECK(items[18].glyph == v8::formui::Glyph::AdditionalInfo);
    CHECK(items[19].glyph == v8::formui::Glyph::Edo);
    CHECK(items[21].glyph == v8::formui::Glyph::List);
    CHECK(items[22].glyph == v8::formui::Glyph::Organizer);
    CHECK(items[24].glyph == v8::formui::Glyph::Help);
}

V8_TEST(form_menu_metrics_match_client_menu) {
    // Метрики — снимок меню «Еще» окна клиента 8.3.27 при 100 % (ADR-0212):
    // меню 781 px высоты, строки по 30 px, подпись с 46, сочетание клавиш
    // прижато к правой кромке за 31 px, подсветка первой строки #FACC1F,
    // разделители #D9D5C2.
    ThemeGuard guard;
    v8::formui::MenuPopup menu;
    menu.setItems(v8::formui::standardPanelMenuItems());
    const QSize size = menu.sizeHint();
    CHECK_EQ(menu.rowHeight(), 30);
    // Высота не зависит от шрифта: 2 px рамки + 25 строк по 30 + 7
    // разделителей по 4 + 1 px поля снизу.
    CHECK_EQ(size.height(), 2 + 25 * 30 + 7 * 4 + 1);

    // Первая строка начинается сразу под рамкой; между двумя разделителями
    // стоят 4 px (2 сверху, линия, 1 снизу).
    CHECK_EQ(menu.itemRect(0).top(), 1);
    CHECK_EQ(menu.itemRect(0).height(), 30);
    CHECK_EQ(menu.itemRect(4).top(), 121);
    CHECK_EQ(menu.itemRect(5).top(), 155);
    CHECK_EQ(menu.separatorRect(5).top(), 153);
    CHECK_EQ(menu.separatorRect(6).top(), 187);
    CHECK_EQ(menu.separatorRect(19).top(), 597);
    CHECK_EQ(menu.itemRect(24).top(), 749);
    CHECK_EQ(menu.itemRect(24).bottom(), 778);

    // Ширина — по самой длинной подписи плюс столбец сочетаний клавиш: сейчас
    // это «Найти: Сейчас нет текущего значения для поиска» (поиска в превью
    // нет, и платформа подписывает пункт так же — ADR-0213) и «Ctrl+Shift+Up»
    // у пунктов перемещения.
    QFont font = v8::formui::style::font();
    const QFontMetrics metrics(font);
    QString longest;
    QString widestShortcut;
    for (const v8::formui::MenuItem& item : menu.items()) {
        if (metrics.horizontalAdvance(item.title) > metrics.horizontalAdvance(longest)) {
            longest = item.title;
        }
        if (metrics.horizontalAdvance(item.shortcut) >
            metrics.horizontalAdvance(widestShortcut)) {
            widestShortcut = item.shortcut;
        }
    }
    CHECK_EQ(longest,
             QStringLiteral("Найти: Сейчас нет текущего значения для поиска"));
    CHECK_EQ(widestShortcut, QStringLiteral("Ctrl+Alt+F"));
    const int expected = 2 + 46 + metrics.horizontalAdvance(longest) + 25 +
                         metrics.horizontalAdvance(widestShortcut) + 31;
    CHECK_EQ(size.width(), expected);

    menu.resize(size);
    const QImage image = render(menu);

    // Рамка меню — #A0A0A0 по всем четырём кромкам (строки 0 и 780, столбцы 0
    // и 389 снимка).
    CHECK_EQ(image.pixelColor(0, 0).name(), QStringLiteral("#a0a0a0"));
    CHECK_EQ(image.pixelColor(menu.width() - 1, 0).name(), QStringLiteral("#a0a0a0"));
    CHECK_EQ(image.pixelColor(0, menu.height() - 1).name(), QStringLiteral("#a0a0a0"));

    // Первая строка подсвечена жёлтым #FACC1F, как у платформы в момент
    // открытия меню.
    CHECK_EQ(image.pixelColor(menu.width() / 2, 10).name(), QStringLiteral("#facc1f"));
    // Верхняя кромка полосы и столбец у рамки подсветкой не залиты: у клиента
    // 8.3.27 подсветка — столбцы 2…494 и строки 2…30 меню 497 px (ADR-0213).
    CHECK_EQ(image.pixelColor(menu.width() / 2, 1).name(), QStringLiteral("#ffffff"));
    CHECK_EQ(image.pixelColor(1, 10).name(), QStringLiteral("#ffffff"));
    CHECK_EQ(image.pixelColor(2, 10).name(), QStringLiteral("#facc1f"));
    // Вторая строка — белый фон: подсветка только у текущего пункта.
    CHECK_EQ(image.pixelColor(menu.width() / 2, 45).name(), QStringLiteral("#ffffff"));

    // Разделитель — линия #D9D5C2 с полем 2 px от кромок.
    CHECK_EQ(image.pixelColor(menu.width() / 2, 153).name(), QStringLiteral("#d9d5c2"));
    CHECK_EQ(image.pixelColor(1, 153).name(), QStringLiteral("#ffffff"));

    // Подпись начинается на 46 px: раньше этого столбца на строке «Создать»
    // чернил нет (там пиктограмма), а после — есть.  Чернила ищем по всему
    // поясу строки, а не по одной линии y = 10: левый край «С» — дуга, и на
    // верхней линии глифа он стоит на несколько пикселей правее начала
    // начертания.  На Linux Arial подменяется метрическим клоном (Liberation
    // Sans), и срез по одной линии выходил за допуск +6, хотя подпись стояла
    // на месте (CI, прогон 49028441799).
    const QRect firstItem = menu.itemRect(0);
    int firstInk = image.width();
    for (int x = v8::formui::style::kMenuTextLeft; x < image.width(); ++x) {
        bool inked = false;
        for (int y = firstItem.top(); y <= firstItem.bottom(); ++y) {
            const QColor pixel = image.pixelColor(x, y);
            if (pixel.red() < 120 && pixel.green() < 120 && pixel.blue() < 120) {
                inked = true;
                break;
            }
        }
        if (inked) {
            firstInk = x;
            break;
        }
    }
    CHECK(firstInk >= v8::formui::style::kMenuTextLeft);
    CHECK(firstInk < v8::formui::style::kMenuTextLeft + 6);
}

V8_TEST(form_menu_standard_form_panel_commands_follow_client_menu) {
    // Меню «Еще» панели самой формы — снимок окна клиента 8.3.27, форма
    // документа авансового отчёта (ADR-0213): пять стандартных команд перед
    // объявленными и шесть в хвосте, с разделителями по строкам 93, 127, 281,
    // 315, 499 и 563 снимка.
    const std::vector<v8::formui::MenuItem> leading =
        v8::formui::standardFormPanelMenuLeading(true);
    CHECK_EQ(leading.size(), 5);
    CHECK_EQ(leading[0].title, QStringLiteral("Перечитать"));
    CHECK_EQ(leading[0].glyph, v8::formui::Glyph::Refresh);
    CHECK_EQ(leading[1].title, QStringLiteral("Скопировать"));
    CHECK_EQ(leading[2].title, QStringLiteral("Пометить на удаление / Снять пометку"));
    CHECK(leading[2].separatorBefore);
    CHECK_EQ(leading[3].title, QStringLiteral("Отменить проведение"));
    CHECK(!leading[3].separatorBefore);
    CHECK_EQ(leading[4].title, QStringLiteral("Показать в списке"));
    CHECK(leading[4].submenu);
    CHECK(leading[4].separatorBefore);

    // «Отменить проведение» платформа показывает только у документа.
    const std::vector<v8::formui::MenuItem> catalog =
        v8::formui::standardFormPanelMenuLeading(false);
    CHECK_EQ(catalog.size(), 4);
    CHECK_EQ(catalog[3].title, QStringLiteral("Показать в списке"));

    const std::vector<v8::formui::MenuItem> trailing =
        v8::formui::standardFormPanelMenuTrailing();
    CHECK_EQ(trailing.size(), 6);
    CHECK_EQ(trailing.front().title, QStringLiteral("Органайзер"));
    CHECK(trailing.front().submenu);
    CHECK_EQ(trailing[2].title, QStringLiteral("Присоединить файлы"));
    CHECK(trailing[2].separatorBefore);
    CHECK_EQ(trailing[4].title, QStringLiteral("Изменить форму…"));
    CHECK(trailing[4].separatorBefore);
    CHECK_EQ(trailing.back().title, QStringLiteral("Справка"));
    CHECK_EQ(trailing.back().shortcut, QStringLiteral("F1"));
}

V8_TEST(form_menu_standard_table_commands_follow_client_menu) {
    // Стандартные команды группы `<CommandSource>Item.<Таблица></CommandSource>`
    // — меню «Еще» панели таблицы «Прочие расходы» (ADR-0213): десять пунктов,
    // разделители перед «Скопировать» и «Сортировать по возрастанию», подпись
    // поиска без значения.
    const std::vector<v8::formui::MenuItem> items =
        v8::formui::standardTableMenuItems();
    CHECK_EQ(items.size(), 10);
    CHECK_EQ(items.front().title, QStringLiteral("Скопировать"));
    CHECK_EQ(items.front().shortcut, QStringLiteral("F9"));
    CHECK(items.front().separatorBefore);
    CHECK_EQ(items[1].title, QStringLiteral("Изменить"));
    CHECK_EQ(items[2].title, QStringLiteral("Удалить"));
    CHECK_EQ(items[2].shortcut, QStringLiteral("Del"));
    CHECK_EQ(items[3].title, QStringLiteral("Закончить редактирование"));
    CHECK_EQ(items[3].shortcut, QStringLiteral("Shift+F2"));
    CHECK_EQ(items[4].title,
             QStringLiteral("Найти: Сейчас нет текущего значения для поиска"));
    CHECK_EQ(items[4].shortcut, QStringLiteral("Ctrl+Alt+F"));
    CHECK(!items[4].separatorBefore);
    CHECK_EQ(items[5].title, QStringLiteral("Расширенный поиск"));
    CHECK_EQ(items[6].title, QStringLiteral("Отменить поиск"));
    CHECK(!items[6].enabled);
    CHECK_EQ(items[7].title, QStringLiteral("Сортировать по возрастанию"));
    CHECK(items[7].separatorBefore);
    CHECK(items[7].glyph == v8::formui::Glyph::SortAsc);
    CHECK(items[8].glyph == v8::formui::Glyph::SortDesc);
    CHECK_EQ(items.back().title, QStringLiteral("Вывести список…"));
    CHECK(items.back().glyph == v8::formui::Glyph::List);
}

V8_TEST(form_menu_platform_command_shortcuts) {
    // Сочетания стандартных команд таблицы — снимок меню клиента 8.3.27
    // (ADR-0213); у «Провести» и «Вывести список…» сочетания нет.
    CHECK_EQ(v8::formui::platformCommandShortcut(
                 QStringLiteral("Form.Item.ПрочиеРасходы.StandardCommand.Add")),
             QStringLiteral("Ins"));
    CHECK_EQ(v8::formui::platformCommandShortcut(
                 QStringLiteral("Form.Item.ПрочиеРасходы.StandardCommand.MoveUp")),
             QStringLiteral("Ctrl+Shift+Up"));
    CHECK_EQ(v8::formui::platformCommandShortcut(
                 QStringLiteral("Form.Item.ПрочиеРасходы.StandardCommand.MoveDown")),
             QStringLiteral("Ctrl+Shift+Down"));
    CHECK_EQ(v8::formui::platformCommandShortcut(
                 QStringLiteral("Form.Item.ПрочиеРасходы.StandardCommand.EndEdit")),
             QStringLiteral("Shift+F2"));
    CHECK(v8::formui::platformCommandShortcut(
              QStringLiteral("Form.Item.ПрочиеРасходы.StandardCommand.Post"))
              .isEmpty());
    CHECK(v8::formui::platformCommandShortcut(QStringLiteral("Form.Command.РазбитьСтроку"))
              .isEmpty());
}

V8_TEST(form_menu_hidden_commands_become_entries) {    // Спрятанные в «Еще» команды панели отдаются с подписями и пиктограммами:
    // из них строится меню у панели, которой платформа не достраивает состав
    // («Заполнить полученными авансами и билетами» панели таблицы, ADR-0150).
    ThemeGuard guard;
    QWidget outer;
    auto* bar = new v8::formui::CommandBar(&outer);
    auto* outerLayout = new QVBoxLayout(&outer);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->addWidget(bar);
    std::vector<v8::formui::Button*> commands;
    for (int index = 0; index < 5; ++index) {
        auto* button = new v8::formui::Button(QStringLiteral("Команда %1").arg(index), bar);
        button->setGlyph(index == 0 ? v8::formui::Glyph::Create : v8::formui::Glyph::Print);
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
    outer.resize(340, 60);
    outer.show();
    QCoreApplication::processEvents();

    const std::vector<v8::formui::OverflowCommand> hidden = bar->overflowCommands();
    CHECK(!hidden.empty());
    CHECK_EQ(int(hidden.size()), bar->overflowTitles().size());
    for (int index = 0; index < int(hidden.size()); ++index) {
        CHECK_EQ(hidden[std::size_t(index)].title, bar->overflowTitles().at(index));
    }
    // Пиктограмма команды переносится в пункт меню.
    CHECK(hidden.front().glyph == v8::formui::Glyph::Print ||
          hidden.front().glyph == v8::formui::Glyph::Create);

    // Меню из спрятанных команд: пункты в том же порядке, без сочетаний клавиш
    // и без разделителей — их у панели таблицы нет.
    v8::formui::MenuPopup menu;
    std::vector<v8::formui::MenuItem> entries;
    for (const v8::formui::OverflowCommand& command : hidden) {
        v8::formui::MenuItem entry;
        entry.title = command.title;
        entry.glyph = command.glyph;
        entries.push_back(entry);
    }
    menu.setItems(entries);
    CHECK_EQ(int(menu.items().size()), int(hidden.size()));
    CHECK_EQ(menu.sizeHint().height(), 2 + int(hidden.size()) * 30 + 1);
    CHECK_EQ(menu.itemRect(0).top(), 1);
}
