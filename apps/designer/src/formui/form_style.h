#pragma once

#include "form_theme.h"

#include <QColor>
#include <QFont>
#include <QString>

/// Метрики управляемой формы 1С:Предприятие 8.3 и цвета текущей гаммы.
///
/// Размеры сняты с эталонных снимков конфигуратора и совпадают с метриками
/// рендерера qtv8reader (MIT, тот же автор): высота поля 25 px, кнопки 26 px,
/// флажок 15×15, закладка 26 px.  Свои элементы управления рисуются вручную:
/// системный стиль Windows не даёт ни нужных пропорций, ни рамки с градиентом
/// кнопки.
///
/// Цвета больше не константы одной палитры: каждая ссылка читает активную
/// гамму (`formui::activePalette()`).  Гаммы и их роли описаны в
/// `form_theme.h`, значения — в `form_theme.cpp`.  Чтобы сменить гамму,
/// достаточно `formui::setTheme(<id>)` и перерисовать/пересоздать контролы.
namespace v8::formui::style {

// Поверхность формы и текст.
inline const QColor& kFormBackground = activePalette().formBackground;
/// Поверхность страницы формы: белый лист у гаммы «1С», иначе — фон формы.
/// Функция, а не ссылка: у гамм без отдельной «бумаги» цвет выводится из
/// `formBackground`, а палитра может смениться между вызовами.
inline QColor pageBackground() {
    const QColor& page = activePalette().pageBackground;
    return page.isValid() ? page : activePalette().formBackground;
}
inline const QColor& kText = activePalette().text;
inline const QColor& kMuted = activePalette().muted;
inline const QColor& kHeading = activePalette().headingText;
inline const QColor& kDisabledText = activePalette().disabledText;

// Поля ввода.
inline const QColor& kFieldBackground = activePalette().fieldBackground;
inline const QColor& kFieldBorder = activePalette().fieldBorder;
inline const QColor& kReadonlyBackground = activePalette().readonlyBackground;
inline const QColor& kBorder = activePalette().border;
inline const QColor& kBorderStrong = activePalette().borderStrong;
inline const QColor& kFocus = activePalette().focus;
inline const QColor& kLink = activePalette().link;
inline const QColor& kSelected = activePalette().selected;
inline const QColor& kHover = activePalette().hover;
inline const QColor& kGreen = activePalette().success;
inline const QColor& kDanger = activePalette().danger;

/// Зелёная отметка флажка и переключателя.  У гаммы «1С» это цвет платформы
/// `checkMark` (#009646), у остальных гамм — их `success`.  Функция, а не
/// ссылка: у большинства гамм `checkMark` невалиден, и значение выводится из
/// `success` при каждом вызове.
inline QColor checkMark() {
    const QColor& mark = activePalette().checkMark;
    return mark.isValid() ? mark : activePalette().success;
}

/// Вид флажков платформы 1С: белая коробка с серой рамкой и зелёная галочка,
/// выходящая за угол.  Включается гаммой «1С» (`PlatformChecks`), остальные
/// гаммы сохраняют заливку акцентом.
inline bool platformChecks() {
    return activePalette().platformChecks;
}

/// Цвет вертикального пунктира между колонками-группами шапки.  У платформы
/// это #DCDCDC, а не цвет рамки поля: замер штрихов окна 8.3.27 при 100 %
/// (x = 615, штрих 4 через 2, цвет 220).  Гаммы без своей роли рисуют линию
/// цветом `border` (ADR-0161).
inline QColor columnSeparator() {
    const QColor& separator = activePalette().columnSeparator;
    return separator.isValid() ? separator : activePalette().border;
}

/// Рамка выпадающего меню команд: у платформы #A0A0A0 — замер меню «Еще»
/// панели списка в окне 8.3.27 при 100 % (строки 0 и 780 снимка, столбцы 0 и
/// 389).  Гаммы без своей роли берут `borderStrong` (ADR-0212).
inline QColor menuBorder() {
    const QColor& color = activePalette().menuBorder;
    return color.isValid() ? color : activePalette().borderStrong;
}

/// Разделитель групп меню: у платформы #D9D5C2 (снимок меню «Еще», строки
/// 153, 187, 251, 375, 499, 563 и 597).  Гаммы без своей роли — `border`.
inline QColor menuSeparator() {
    const QColor& color = activePalette().menuSeparator;
    return color.isValid() ? color : activePalette().border;
}

/// Подсветка строки меню под курсором: у платформы #FACC1F — так закрашена
/// первая строка меню «Еще» в снимке клиента 8.3.27 (строки 2…30).  Гаммы без
/// своей роли подсвечивают строку `selected`.
inline QColor menuHighlight() {
    const QColor& color = activePalette().menuHighlight;
    return color.isValid() ? color : activePalette().selected;
}

/// Сочетание клавиш в строке меню: у платформы серый #999999 (снимок меню
/// «Еще», «Ins» на x 345…359).  Гаммы без своей роли — `muted`.
inline QColor menuShortcut() {
    const QColor& color = activePalette().menuShortcut;
    return color.isValid() ? color : activePalette().muted;
}

// Встроенная кнопка поля: список, выбор, календарь.
inline const QColor& kFieldButtonTop = activePalette().fieldButtonTop;
inline const QColor& kFieldButtonBottom = activePalette().fieldButtonBottom;
inline const QColor& kFieldButtonHoverTop = activePalette().fieldButtonHoverTop;
inline const QColor& kFieldButtonHoverBottom = activePalette().fieldButtonHoverBottom;

// Обычная кнопка: белый градиент, подсветка акцентом, нажатое состояние.
inline const QColor& kButtonBorder = activePalette().buttonBorder;
inline const QColor& kButtonBorderBottom = activePalette().buttonBorderBottom;
inline const QColor& kButtonFaceBottom = activePalette().buttonFaceBottom;
inline const QColor& kButtonHoverBorder = activePalette().buttonHoverBorder;
inline const QColor& kButtonHoverTop = activePalette().buttonHoverTop;
inline const QColor& kButtonHoverBottom = activePalette().buttonHoverBottom;
inline const QColor& kButtonDownTop = activePalette().buttonDownTop;
inline const QColor& kButtonDownBottom = activePalette().buttonDownBottom;
inline const QColor& kButtonDownBorder = activePalette().buttonDownBorder;

// Кнопка по умолчанию.
inline const QColor& kButtonPrimaryTop = activePalette().buttonPrimaryTop;
inline const QColor& kButtonPrimaryBottom = activePalette().buttonPrimaryBottom;
inline const QColor& kButtonPrimaryBorder = activePalette().buttonPrimaryBorder;
inline const QColor& kButtonPrimaryBorderBottom = activePalette().buttonPrimaryBorderBottom;
inline const QColor& kPrimaryText = activePalette().primaryText;
inline const QColor& kButtonDisabledFace = activePalette().buttonDisabledFace;
inline const QColor& kButtonDisabledBorder = activePalette().buttonDisabledBorder;

// Закладки и таблица.
inline const QColor& kTabBackground = activePalette().tabBackground;
inline const QColor& kTabBorder = activePalette().tabBorder;
inline const QColor& kTableHeader = activePalette().tableHeader;
inline const QColor& kTableGrid = activePalette().tableGrid;
inline const QColor& kTableBorder = activePalette().tableBorder;
inline const QColor& kTableAlternate = activePalette().tableAlternate;

// Метрики 1С 8.3, в логических пикселях.  Кегль — 13 px: это 10 pt при
// 96 точках на дюйм, шрифт управляемых форм платформы по умолчанию (Arial 10).
// Замер снимка клиента 8.3.27 при 100 %
// (`designer-form-avans-platform-osnovnoe.png`) по чернилам строк: значение
// «Утвержден» 64 px, «26.09.2025» 63, подпись «Номер:» 38…40, «Организация:»
// 75…78, «Закупка под деятельность:» 157, «Итого (Остаток 22 000 RUB Перерасход
// 30 000 RUB )» 321 — это Arial 13 px (62/64/41/80/164/323) с точностью 1–4 px.
// Прежние 12 px в Segoe UI выходили на 5–9 px уже на каждой строке, а ширина
// шрифта 12 px набирала колонку подписей на 10 px уже клиентской (ADR-0153,
// ADR-0162).  Высоты полей 25 px, кнопок 26 px, флажка 15 px и строк таблицы
// 26 px от кегля не зависят и не менялись.
inline constexpr int kFontPixels = 13;
inline constexpr int kFontSmallPixels = 12;
/// Кегль подписи закладки страницы: у клиента 8.3.27 ячейка «Основное» 80 px
/// при тексте 57, то есть 12 px (Arial 12 — 56, Arial 13 — 63): подписи ленты
/// платформа рисует интерфейсным кеглем 9 pt, а не шрифтом полей 10 pt
/// (ADR-0162).
inline constexpr int kTabFontPixels = 12;
inline constexpr int kFontTitlePixels = 20;
inline constexpr int kFieldHeight = 25;
inline constexpr int kButtonHeight = 26;
inline constexpr int kFlatButtonHeight = 25;
inline constexpr int kCheckSize = 15;
/// Шаг строк формы: зазор между соседними элементами одного контейнера —
/// 9 px.  Замер клиента 8.3.27 при 100 % (`designer-form-avans-platform-osnovnoe.png`):
/// верхние границы строк правой колонки шапки — 260, 294, 328, 361, то есть
/// поле 25 px плюс зазор 9 px; «Комментарий» стоит через те же 9 px после
/// ряда флажка (377 -> 387).  Прежние 6 px брались из собственного превью,
/// а не со снимка платформы (ADR-0152).
inline constexpr int kRowGap = 9;
/// Поле страницы формы: первая строка стоит в 8 px под лентой закладок и
/// столько же слева — содержимое страницы у клиента 8.3.27 занимает 232…950
/// при листе 224…960, то есть 718 px (ADR-0152, ADR-0154).
inline constexpr int kPageInset = 8;
/// Поле содержимого самой формы (панель команд, строка «Статус», подвал): 1С
/// кладёт его вплотную к листу, а не в поле страницы.  У клиента 8.3.27 лист
/// начинается на 224, а «Статус:» преамбулы и «Состояние ЭДО:» подвала — на
/// 225, тогда как содержимое страницы — на 232 (ADR-0162).  Прежние 8 px
/// стояли и здесь, и преамбула с подвалом ехали на 7 px правее клиента.
inline constexpr int kFormInset = 1;
/// Шапка таблицы в окне платформы 8.3.27 при 100 %: полоса заголовка группы
/// (`ColumnGroup`) 297..325 и строка заголовков колонок 327..355 — по 29 px
/// (#F2F2F2, линии #CCCCCC).  Прежние 24/20 были сняты с собственного превью,
/// а не с платформы (ADR-0147, ADR-0148).
inline constexpr int kTableHeaderHeight = 29;
/// Строка таблицы с данными — 26 px: на снимке клиента 8.3.27 при 100 % строка
/// документа «Расходы» занимает 359..384, под ней 1 px линии #E6E6E6.  Прежние
/// 20 px были сняты с собственного превью, а не с платформы (ADR-0147,
/// ADR-0148).
inline constexpr int kTableRowHeight = 26;
/// Полоса заголовка группы колонок таблицы (`ColumnGroup`): 1С ставит её над
/// обычной шапкой, поэтому шапка с группами выше на эту строку.
inline constexpr int kTableGroupHeaderHeight = 29;
/// Колонка-значок таблицы: у поля-картинки нет ни подписи, ни данных, и 1С
/// отводит ей место одного значка.  Тем же числом ограничен минимум секции
/// шапки: стиль держит общий минимум в 44 px, и узкая колонка (объявленные
/// 4 единицы — 37 px) иначе раздувалась бы до него.
inline constexpr int kIconColumnWidth = 30;
/// Панель команд листа: 24 px у кнопки по умолчанию (154..177 в окне
/// платформы), 34 px у полосы с полями.  Высота ленты закладок — 28 px
/// (224..251), а не 26 (ADR-0148).
inline constexpr int kCommandBarHeight = 27;
inline constexpr int kTabHeight = 28;
/// Строка выпадающего меню команд.  Снимок меню «Еще» панели списка в окне
/// клиента 8.3.27 при 100 % (ADR-0212): 25 пунктов и 7 разделителей дают меню
/// 781 px, а между двумя линиями-разделителями стоят 30 px строки и 4 px
/// разделителя (153 → 187 — один пункт, 187 → 251 — два).
inline constexpr int kMenuRowHeight = 30;
/// Пиктограмма пункта меню: 16×16 на 19 px от левой кромки (снимок меню
/// «Еще»: рисунок «Скопировать» занимает x 19…30, подпись начинается с 46).
inline constexpr int kMenuIconLeft = 19;
inline constexpr int kMenuIconSize = 16;
/// Подпись пункта меню — 46 px от левой кромки (снимок меню «Еще»).
inline constexpr int kMenuTextLeft = 46;
/// Сочетание клавиш прижато к правой кромке: «Ins» кончается на 359 при
/// ширине меню 390, то есть 31 px поля.
inline constexpr int kMenuShortcutRight = 31;
/// Треугольник подменю кончается за 15 px до правой кромки (снимок меню
/// «Еще»: x 368…375 при ширине 390).
inline constexpr int kMenuArrowRight = 15;
inline constexpr int kMenuArrowWidth = 5;
inline constexpr int kMenuArrowHeight = 9;
/// Столбик сочетаний клавиш отделён от подписи: «Пометить на удаление / Снять
/// пометку» кончается на 275, «Ctrl+Alt+F» начинается на 300 (снимок меню).
inline constexpr int kMenuShortcutGap = 25;
/// Разделитель групп: 2 px отступа сверху, линия 1 px, 1 px снизу; линия идёт
/// с полем 2 px от кромок (снимок меню «Еще»: строка 153 закрашена с x 2 по
/// x 387 при ширине 390).
inline constexpr int kMenuSeparatorGapAbove = 2;
inline constexpr int kMenuSeparatorGapBelow = 1;
inline constexpr int kMenuSeparatorInset = 2;
/// Поле меню: первая строка начинается сразу под рамкой (снимок меню «Еще»:
/// подсветка «Создать» — строки 2…30 при рамке в строке 0), а под последней
/// строкой перед рамкой остаётся 1 px (25 пунктов и 7 разделителей дают меню
/// 781 px: 2 рамки + 750 + 28 + 1).
inline constexpr int kMenuPaddingTop = 0;
inline constexpr int kMenuPaddingBottom = 1;

// Геометрия внутри метрик 1С: у полей ввода платформа срезает ровно один
// пиксель угла, у кнопок — 2–3 px.  Замер клиента 8.3.27 при 100 %
// (`designer-form-avans-platform-osnovnoe.png`): рамка поля «Организация»
// начинается с 790 по верхней грани при левой грани 789, у «Комментария» — с
// 353 при левой 352, то есть радиус 1 px; кнопки («Добавить билет») срезают
// 2–3 px.  Высоты остаются эталонными (25/26/15 px), поэтому координаты
// элементов формы не меняются.  Прежние 4 px у поля были сняты с собственного
// превью, а не со снимка платформы (ADR-0147, ADR-0158).
inline constexpr qreal kFieldRadius = 1.0;
inline constexpr qreal kButtonRadius = 3.0;
inline constexpr qreal kCheckRadius = 3.0;

/// Шрифт формы: классический Arial с откатом на Tahoma, Segoe UI и Liberation
/// Sans.  Пиксельный размер, а не пункты: метрики 1С сняты в пикселях.
///
/// Семейство выбрано замером окна клиента 8.3.27 при 100 % — по чернилам
/// одних и тех же строк против отрисованных PIL: «Номер:» 40 px (Arial 12 —
/// 40, Tahoma 13 — 40, Segoe UI 12 — 38), «Организация:» 78 (78/79/74),
/// «Комментарий:» 80 (80/81/76), «Подотчётное лицо:» 111 (109/111/104),
/// «Утвержден» значения 64 (62/65/59), «26.09.2025» 63 (62/64/54), подпись
/// закладки «Основное» 57 (56/57/55), «Итого (Остаток 22 000 RUB Перерасход
/// 30 000 RUB )» 321 (323/316/316).  Arial даёт самое ровное совпадение по
/// подписям и значениям сразу: платформа рисует форму своим шрифтом по
/// умолчанию, а не интерфейсным Segoe UI (ADR-0162).  Segoe UI оставлен в
/// списке отката: на нём проверялись прошлые снимки.
///
/// Liberation Sans стоит перед Noto Sans, потому что Arial — шрифт
/// проприетарный и в Linux-пакет не входит: у системы остаётся его
/// метрический клон, набранный теми же ширинами знаков, и форма сохраняет
/// раскладку снимка клиента.  Noto Sans шире Arial, поэтому он последний.
inline QFont font(int pixels = kFontPixels, bool bold = false) {
    QFont value;
    value.setFamilies({QStringLiteral("Arial"), QStringLiteral("Tahoma"),
                       QStringLiteral("Segoe UI"),
                       QStringLiteral("Segoe UI Variable Text"),
                       QStringLiteral("Liberation Sans"),
                       QStringLiteral("Noto Sans")});
    value.setPixelSize(pixels);
    value.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return value;
}

/// Подключает системные шрифты формы, если база шрифтов их не видит.
///
/// Headless-платформа Qt (`QT_QPA_PLATFORM=offscreen`, а на ней работают
/// снимки превью, таблица `--form-preview-dump` и тесты) свой каталог шрифтов
/// не читает: в базе остаются только шрифты, приложенные к приложению, — Inter
/// и Roboto Mono из Qlementine.  Тогда `font()` вместо Arial получает Inter,
/// подписи выходят на 15 % шире и на 1 px выше, и превью расходится с окном
/// клиента не в правилах раскладки, а в метриках шрифта: у клиента 8.3.27
/// «Организация:» занимает 78 px, у превью на offscreen — те же 78 при
/// подменённом шрифте, 78 у Arial и 73 у Segoe UI (ADR-0162).  Под окном
/// Windows шрифты на месте, и вызов ничего не делает.
void ensureFormFonts();

} // namespace v8::formui::style
