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

// Метрики 1С 8.3, в логических пикселях.  Кегль — 12 px: это 9 pt Segoe UI,
// шрифт управляемых форм платформы по умолчанию.  Замер ink-ширин подписей
// на снимке клиента 8.3.27 при 100 % (`designer-form-avans-platform-osnovnoe.png`)
// против превью: «Подотчетное лицо:» 111 против 123, «Организация:» 80 против
// 86, «Подразделение:» 97 против 104, «Закупка под деятельность:» 162 против
// 173, «Комментарий:» 83 против 91 — отношения 0,90…0,94, среднее 0,923, то
// есть ровно 12/13.  Прежние 13 px брались из собственного превью, а не со
// снимка платформы (ADR-0147, ADR-0153); высоты полей 25 px, кнопок 26 px,
// флажка 15 px и строк таблицы 26 px от кегля не зависят и остались прежними.
inline constexpr int kFontPixels = 12;
inline constexpr int kFontSmallPixels = 12;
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

/// Шрифт формы: классический Segoe UI с откатом на Segoe UI Variable Text,
/// Noto Sans и Arial.  Пиксельный размер, а не пункты: метрики 1С сняты в
/// пикселях.
///
/// Семейство выбрано по замеру окна платформы 8.3.27: классическим Segoe UI
/// подписи закладок формы «АвансовыйОтчет» совпадают с эталоном до 1–2 px
/// («Основное»: у клиента 58 px ink, у превью 63 px при 13 px и 58 px при
/// 12 px), а у Variable Text те же подписи на 4–10 % уже, и форма расходится
/// с 1С.  Variable Text остаётся первым запасным вариантом.
inline QFont font(int pixels = kFontPixels, bool bold = false) {
    QFont value;
    value.setFamilies({QStringLiteral("Segoe UI"),
                       QStringLiteral("Segoe UI Variable Text"),
                       QStringLiteral("Noto Sans"), QStringLiteral("Arial")});
    value.setPixelSize(pixels);
    value.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return value;
}

} // namespace v8::formui::style
