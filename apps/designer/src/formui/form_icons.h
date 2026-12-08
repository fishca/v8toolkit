#pragma once

#include <QRectF>

class QPainter;
class QPixmap;
class QString;

namespace v8::formui {

/// Пиктограммы команд формы.  Рисуются вручную в палитре 1С: у команд
/// «Создать», «Изменить», «Печать» и других свои узнаваемые пиктограммы, а
/// стандартный набор Qt выглядит как иконки Windows и на форме 1С чужой.
enum class Glyph {
    None,
    Create,
    CreateBasedOn,
    Copy,
    Change,
    Pencil,
    Print,
    Search,
    Filter,
    Save,
    Delete,
    Refresh,
    Help,
    More,
    List,
    Up,
    Down,
    /// Зелёная галочка «Провести».
    Post,
    /// Стрелка «Открыть» рядом со ссылочным полем.
    Open,
    /// Значок предупреждения: у поля-картинки 1С показывает «Внимание».
    Warning,
};

/// Вид подменю, состав которого платформа достраивает сама: у стандартных
/// групп («Создать на основании», «Печать», «Отчеты», «Заполнение») 1С рисует
/// пиктограмму и представление группы, а не картинку из записи формы —
/// запись хранит снимок автозаполнения прежней версии платформы (ADR-0139).
struct StandardSubmenu {
    /// Подпись — стандартная группа платформы.
    bool known = false;
    /// Группа рисуется подписью, без пиктограммы («Создать на основании»).
    bool textOnly = false;
    /// Пиктограмма группы; `None` — стандартная картинка не найдена.
    Glyph glyph = Glyph::None;
};

/// Вид стандартной группы по её подписи: в 1С подписи этих групп даёт
/// платформа, поэтому таблица маленькая и не зависит от конфигурации.
StandardSubmenu standardSubmenuLook(const QString& title);

/// Рисует пиктограмму в квадрате `rect` (обычно 16×16).
void paintGlyph(QPainter& painter, Glyph glyph, const QRectF& rect);

/// Пиктограмма растром: значок декорации или поля-картинки — это `QLabel` с
/// готовым изображением, а не кнопка с собственным `paintEvent`.
QPixmap glyphPixmap(Glyph glyph, int size = 16);

} // namespace v8::formui
