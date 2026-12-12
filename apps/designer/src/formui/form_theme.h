#pragma once

#include <QColor>
#include <QString>

#include <vector>

/// Гаммы собственных элементов управления формы.
///
/// Один и тот же набор контролов рисуется цветами выбранной гаммы.  Цвета
/// сгруппированы по ролям, а не по виджетам: палитра описывает поверхность,
/// поля, акцент, кнопки, закладки и таблицу, и любой контрол берёт из неё
/// свои пять-десять ролей.  Так новая гамма — это один набор значений в
/// `form_theme.cpp`, а не правки в paintEvent каждого класса.
namespace v8::formui {

struct Palette {
    // Поверхность формы и текст.  Текст не чёрный: у каждой гаммы свой
    // оттенок чернил, а headingText — более тёмный акцент для заголовков,
    // шапки таблицы и активной закладки.  Контраст всех текстовых ролей
    // проверяется в ADR-0021: body/muted/heading/link не ниже 4,5:1,
    // disabled — не ниже 3:1.
    QColor formBackground;
    /// Поверхность страницы формы (белый «лист» закладки) и полей внутри неё.
    /// Невалидный цвет — страница того же цвета, что форма: гаммы без
    /// «бумажного» листа выглядят как раньше.  У гаммы «1С» фон формы серый
    /// (так его рисует Конфигуратор), а страница — белая.
    QColor pageBackground;
    QColor text;
    QColor muted;
    QColor headingText;
    QColor disabledText;

    // Поля ввода и общие линии.
    QColor fieldBackground;
    QColor fieldBorder;
    QColor readonlyBackground;
    QColor border;
    QColor borderStrong;
    QColor focus;
    QColor link;
    QColor selected;
    QColor hover;
    QColor success;
    QColor danger;

    // Встроенная кнопка поля: список, выбор, календарь.
    QColor fieldButtonTop;
    QColor fieldButtonBottom;
    QColor fieldButtonHoverTop;
    QColor fieldButtonHoverBottom;

    // Обычная выпуклая кнопка.
    QColor buttonFaceBottom;
    QColor buttonBorder;
    QColor buttonBorderBottom;
    QColor buttonHoverTop;
    QColor buttonHoverBottom;
    QColor buttonHoverBorder;
    QColor buttonDownTop;
    QColor buttonDownBottom;
    QColor buttonDownBorder;

    // Кнопка по умолчанию.
    QColor buttonPrimaryTop;
    QColor buttonPrimaryBottom;
    QColor buttonPrimaryBorder;
    QColor buttonPrimaryBorderBottom;
    QColor primaryText;

    QColor buttonDisabledFace;
    QColor buttonDisabledBorder;

    // Закладки и таблица.
    QColor tabBackground;
    QColor tabBorder;
    QColor tableHeader;
    QColor tableGrid;
    QColor tableBorder;
    QColor tableAlternate;

    // Флажок и переключатель.  `checkMark` — зелёная отметка: у платформы это
    // #009646 (замер галочки флажка «Цена включает НДС» и точки переключателя
    // в окне клиента 8.3.27 при 100 %).  Невалидный цвет — отметка берётся из
    // `success`.  `platformChecks` включает вид платформы: белая коробка
    // 15×15 с рамкой `fieldBorder` и зелёная галочка, выходящая за верхний
    // правый угол; без него флажок заливается акцентом (вид Fluent).
    QColor checkMark;
    bool platformChecks = false;

    // Пунктирный разделитель колонок шапки формы.  У платформы это #DCDCDC:
    // замер штрихов между колонками авансового отчёта 8.3.27 при 100 % даёт
    // 4 px через 2 px цветом 220 (x = 615, строки 260…377).  Невалидный цвет —
    // линия берётся из `border` (ADR-0161).
    QColor columnSeparator;

    // Выпадающее меню команд («Еще», подменю группы).  У платформы оно рисуется
    // не темой Qt, а своим меню: белая панель в рамке #A0A0A0, разделитель
    // групп #D9D5C2, подсветка строки под курсором #FACC1F, сочетание клавиш
    // серым #999999 — замер снимка меню «Еще» панели списка в окне клиента
    // 8.3.27 при 100 % (ADR-0212).  Невалидный цвет — роли берутся из
    // `borderStrong`, `border`, `selected` и `muted` (ADR-0212).
    QColor menuBorder;
    QColor menuSeparator;
    QColor menuHighlight;
    QColor menuShortcut;
};

/// Светлое и тёмное оформление одной и той же гаммы.  Тёмная палитра не
/// хранится отдельным списком значений: она выводится из светлой (см.
/// `form_theme.cpp`), поэтому новая гамма по-прежнему задаётся одним набором
/// цветов, а обе темы остаются согласованными по оттенку.
enum class Appearance { Light, Dark };

struct Theme {
    QString id;
    QString name;
    QString description;
    Palette light;
    Palette dark;
};

/// Все гаммы в порядке показа в галерее.
const std::vector<Theme>& themes();

/// Гамма по идентификатору или `nullptr`, если такого идентификатора нет.
const Theme* findTheme(const QString& id);

/// Гамма по умолчанию, пока пользователь не выбрал другую.
QString defaultThemeId();

/// Текущая палитра: её читают все элементы управления при отрисовке.
const Palette& activePalette();

/// Текущая гамма (id, имя, описание, светлая и тёмная палитры).
const Theme& currentTheme();

/// Светлая или тёмная половина текущей гаммы.
Appearance appearance();
void setAppearance(Appearance mode);

/// Выбор оформления: сохранённый, иначе системный (Windows «Светлая/Тёмная»),
/// иначе светлый.
Appearance savedAppearance();
void saveAppearance(Appearance mode);

/// Делает гамму текущей.  `false` — неизвестный id, палитра не меняется.
bool setTheme(const QString& id);

/// Сохранённая основная гамма из настроек или гамма по умолчанию.
QString savedThemeId();

/// Запоминает гамму как основную для следующих запусков.
void saveThemeAsDefault(const QString& id);

} // namespace v8::formui
