#pragma once

#include <QRectF>

class QPainter;
class QPixmap;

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

/// Рисует пиктограмму в квадрате `rect` (обычно 16×16).
void paintGlyph(QPainter& painter, Glyph glyph, const QRectF& rect);

/// Пиктограмма растром: значок декорации или поля-картинки — это `QLabel` с
/// готовым изображением, а не кнопка с собственным `paintEvent`.
QPixmap glyphPixmap(Glyph glyph, int size = 16);

} // namespace v8::formui
