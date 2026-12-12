#include "form_theme.h"
#include "form_style.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QSettings>
#include <QStyleHints>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace v8::formui {

namespace {

QColor rgb(std::uint32_t value) {
    return QColor(static_cast<int>((value >> 16) & 0xFFu), static_cast<int>((value >> 8) & 0xFFu),
                  static_cast<int>(value & 0xFFu));
}

/// Смешение двух цветов: t = 0 даёт `a`, t = 1 — `b`.
QColor mix(const QColor& a, const QColor& b, qreal t) {
    const qreal k = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(a.redF() * (1.0 - k) + b.redF() * k,
                            a.greenF() * (1.0 - k) + b.greenF() * k,
                            a.blueF() * (1.0 - k) + b.blueF() * k);
}

/// Относительная яркость по WCAG: по ней считается контраст текста.
qreal luminance(const QColor& color) {
    const auto channel = [](qreal value) {
        return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) +
           0.0722 * channel(color.blueF());
}

qreal contrast(const QColor& a, const QColor& b) {
    const qreal first = luminance(a);
    const qreal second = luminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

/// Тёмный или светлый текст на заливке: выбирается тот, что контрастнее.
QColor bestTextOn(const QColor& background) {
    const QColor white(0xFF, 0xFF, 0xFF);
    const QColor black(0x00, 0x00, 0x00);
    return contrast(background, white) >= contrast(background, black) ? white : black;
}

/// Тёмная половина гаммы выводится из светлой, а не задаётся вторым списком
/// из сорока цветов.  Оттенок берётся у акцента, поэтому индиго остаётся
/// синим, а янтарь — тёплым; яркости подобраны так, чтобы основной текст,
/// вторичный текст, заголовки, ссылки и подпись акцентной кнопки проходили
/// порог контраста (4,5:1; недоступный текст — 3:1).
Palette darkVariant(const Palette& light) {
    // Целочисленный HSV, а не getHsvF: в Qt 6.5 он возвращает qreal, в 6.9 —
    // float, а проект собирается на обоих.
    int hue = 218;
    int saturation = 0;
    int value = 0;
    light.focus.getHsv(&hue, &saturation, &value);
    if (hue < 0) {
        hue = 218;
    }
    const auto tint = [hue](int sat, int val) { return QColor::fromHsv(hue, sat, val); };
    const QColor white(0xFF, 0xFF, 0xFF);
    const QColor black(0x00, 0x00, 0x00);

    const QColor background = tint(34, 26);
    const QColor text = tint(18, 242);
    const QColor fieldBackground = tint(34, 42);
    const QColor accent = light.focus;
    const QColor primaryTop = mix(accent, white, 0.18);
    // «Бумага» страницы есть только у гамм, где фон формы — отдельная
    // поверхность; в тёмной половине она на два шага светлее фона.
    const QColor page = light.pageBackground.isValid() ? tint(34, 36) : QColor();

    return {
        .formBackground = background,
        .pageBackground = page,
        .text = text,
        .muted = mix(text, background, 0.47),
        .headingText = mix(accent, white, 0.55),
        // Смещение 0,55, а не 0,62: на поле (оно светлее фона) текст даёт
        // 3,2:1, а не 2,6:1 — порог 3:1 для недоступного текста.
        .disabledText = mix(text, background, 0.55),
        .fieldBackground = fieldBackground,
        .fieldBorder = mix(text, background, 0.70),
        .readonlyBackground = tint(32, 36),
        .border = mix(text, background, 0.84),
        .borderStrong = mix(text, background, 0.72),
        .focus = mix(accent, white, 0.22),
        .link = mix(light.link, white, 0.50),
        .selected = mix(accent, background, 0.64),
        .hover = mix(accent, background, 0.90),
        .success = mix(light.success, white, 0.35),
        .danger = mix(light.danger, white, 0.35),
        .fieldButtonTop = tint(36, 48),
        .fieldButtonBottom = tint(36, 41),
        .fieldButtonHoverTop = tint(36, 56),
        .fieldButtonHoverBottom = tint(36, 49),
        .buttonFaceBottom = tint(36, 40),
        .buttonBorder = mix(text, background, 0.70),
        .buttonBorderBottom = mix(text, background, 0.62),
        .buttonHoverTop = tint(40, 50),
        .buttonHoverBottom = tint(40, 45),
        .buttonHoverBorder = mix(accent, white, 0.22),
        .buttonDownTop = tint(40, 44),
        .buttonDownBottom = tint(40, 39),
        .buttonDownBorder = accent,
        .buttonPrimaryTop = primaryTop,
        .buttonPrimaryBottom = mix(accent, white, 0.06),
        .buttonPrimaryBorder = mix(accent, black, 0.20),
        .buttonPrimaryBorderBottom = mix(accent, black, 0.28),
        .primaryText = bestTextOn(primaryTop),
        .buttonDisabledFace = tint(30, 34),
        .buttonDisabledBorder = mix(text, background, 0.82),
        .tabBackground = tint(32, 30),
        .tabBorder = mix(text, background, 0.80),
        .tableHeader = tint(32, 34),
        .tableGrid = mix(text, background, 0.86),
        .tableBorder = mix(text, background, 0.74),
        .tableAlternate = tint(32, 29),
        .checkMark = light.checkMark.isValid() ? mix(light.checkMark, white, 0.35) : QColor(),
        .platformChecks = light.platformChecks,
        // Пунктир колонок: у светлых гамм цвет свой, в тёмной он светлеет к
        // чернилам, иначе линия сливается с фоном.
        .columnSeparator = light.columnSeparator.isValid()
                               ? mix(light.columnSeparator, white, 0.35)
                               : QColor(),
        // Меню команд: рамка и разделитель светлеют к чернилам, подсветка
        // берётся из акцента, а сочетание клавиш — из вторичного текста.
        // Светлая подсветка платформы (#FACC1F) в тёмной половине была бы
        // ярким пятном, поэтому её место занимает акцент (ADR-0212).
        .menuBorder = mix(text, background, 0.70),
        .menuSeparator = light.menuSeparator.isValid()
                             ? mix(light.menuSeparator, text, 0.80)
                             : QColor(),
        .menuHighlight = mix(accent, background, 0.35),
        .menuShortcut = mix(text, background, 0.47),
    };
}

/// Индиго: холодная синяя гамма с плотным акцентом.  Белые поля и спокойный
/// фон, чтобы длинные формы не утомляли, а кнопка по умолчанию и фокус
/// читались сразу.
/// Нейтральная светлая гамма Конфигуратора 1С: серый фон формы, белые поля,
/// синий фокус и табличные заголовки без декоративной подкраски.  Это не
/// копия скина платформы, а база для сравнения макета с 1С.
Palette oneCPalette() {
    return {
        // Фон формы — серый, как у окна Конфигуратора: на нём лежат
        // командная панель, лента закладок и панель итогов, а страница формы
        // остаётся белым листом (pageBackground).  #F2F2F2 — цвет клиентской
        // области окна 8.3.27 при 100 % (ADR-0149).
        .formBackground = rgb(0xF2F2F2),
        .pageBackground = rgb(0xFFFFFF),
        // Значения полей и текст строк таблицы — #333333, подписи полей и
        // заголовки колонок — #4D4D4D: ядро чернил на снимке клиента 8.3.27
        // при 100 % («Утвержден», «Торговый дом "Кон», «Чек на оплату
        // гостиницы» — 51; «Номер:», «Организация:», «Документ, подтверждающий
        // расходы» — 77).  Прежние #1A1A1A и #555555 были сняты с собственного
        // превью (ADR-0147, ADR-0158).
        .text = rgb(0x333333),
        .muted = rgb(0x4D4D4D),
        .headingText = rgb(0x1A1A1A),
        .disabledText = rgb(0x8A8A8A),
        .fieldBackground = rgb(0xFFFFFF),
        // Рамка поля, ободок переключателя и коробка флажка на снимке клиента
        // 8.3.27 при 100 % — #A0A0A0 (левый край поля «Организация» — 789,
        // ободок переключателя «Мультивалютный» — 324, коробка флажка «Цена
        // включает НДС» — 789).  Было #A6A6A6 (ADR-0151).
        .fieldBorder = rgb(0xA0A0A0),
        .readonlyBackground = rgb(0xF5F5F5),
        .border = rgb(0xD2D2D2),
        .borderStrong = rgb(0xA8A8A8),
        .focus = rgb(0x5B9BD5),
        .link = rgb(0x1A5FB4),
        .selected = rgb(0xD6E8F7),
        .hover = rgb(0xECECEC),
        .success = rgb(0x2E7D32),
        .danger = rgb(0xB00020),
        .fieldButtonTop = rgb(0xFAFAFA),
        .fieldButtonBottom = rgb(0xE6E6E6),
        .fieldButtonHoverTop = rgb(0xFFFFFF),
        .fieldButtonHoverBottom = rgb(0xDCE8F5),
        // Выпуклая кнопка платформы: лицо — градиент от белого (верхняя
        // половина) к #ECECEC, верхняя и боковые грани #B2B2B2, нижняя
        // #9B9B9B.  Замер по кнопке «Добавить билет» окна 8.3.27 при 100 %:
        // строка 261 — #B2B2B2, 262..273 — #FFFFFF, 274..284 — спад
        // #FEFEFE…​#ECECEC, 285 — #9B9B9B (ADR-0148).
        .buttonFaceBottom = rgb(0xECECEC),
        .buttonBorder = rgb(0xB2B2B2),
        .buttonBorderBottom = rgb(0x9B9B9B),
        .buttonHoverTop = rgb(0xFFFFFF),
        .buttonHoverBottom = rgb(0xE8F1FA),
        .buttonHoverBorder = rgb(0x5B9BD5),
        .buttonDownTop = rgb(0xD6E8F7),
        .buttonDownBottom = rgb(0xC5DDF2),
        .buttonDownBorder = rgb(0x3E7CB5),
        // Кнопка по умолчанию — насыщенный жёлтый градиент платформы:
        // замер окна 8.3.27 при 100 % даёт #FFE83C сверху, #EDD100 снизу и
        // 1 px рамку #AA9600.  Прежние бледные #FFF0A8/#FFE27A были сняты с
        // собственного превью (ADR-0147, ADR-0148).
        .buttonPrimaryTop = rgb(0xFFE83C),
        .buttonPrimaryBottom = rgb(0xEDD100),
        .buttonPrimaryBorder = rgb(0xAA9600),
        .buttonPrimaryBorderBottom = rgb(0x968400),
        .primaryText = rgb(0x1A1A1A),
        .buttonDisabledFace = rgb(0xF0F0F0),
        .buttonDisabledBorder = rgb(0xD0D0D0),
        // Лента закладок и шапка таблицы — цвета окна платформы 8.3.27 при
        // 100 %: фон неоткрытой закладки #EBEBEB с линией #B3B3B3, шапка
        // таблицы #F2F2F2 с линиями #CCCCCC и внешней рамкой #A0A0A0
        // (ADR-0148).
        .tabBackground = rgb(0xEBEBEB),
        .tabBorder = rgb(0xB3B3B3),
        .tableHeader = rgb(0xF2F2F2),
        .tableGrid = rgb(0xCCCCCC),
        .tableBorder = rgb(0xA0A0A0),
        .tableAlternate = rgb(0xF7F7F7),
        // Отметка платформы: зелёная галочка флажка и точка переключателя
        // ровно #009646 — замер по снимку клиента 8.3.27 при 100 % (пиксели
        // (0, 150, 70) в обеих фигурах).  У остальных гамм отметка — `success`.
        .checkMark = rgb(0x009646),
        .platformChecks = true,
        // Пунктир между колонками шапки — #DCDCDC: замер штрихов окна 8.3.27
        // при 100 % (x = 615, строки 260…377, штрих 4 через 2, цвет 220).
        // Прежняя линия была цвета рамки #D2D2D2 — на 5 уровней темнее
        // (ADR-0161).
        .columnSeparator = rgb(0xDCDCDC),
        // Меню команд платформы: белая панель в рамке #A0A0A0, группы
        // разделены линией #D9D5C2, строка под курсором залита #FACC1F, а
        // сочетание клавиш набрано серым #999999.  Замер снимка меню «Еще»
        // панели списка в окне клиента 8.3.27 при 100 % (ADR-0212):
        // рамка — строки 0 и 780, столбцы 0 и 389; разделители — строки 153,
        // 187, 251, 375, 499, 563 и 597; подсветка — строки 2…30; «Ins» —
        // x 345…359.
        .menuBorder = rgb(0xA0A0A0),
        .menuSeparator = rgb(0xD9D5C2),
        .menuHighlight = rgb(0xFACC1F),
        .menuShortcut = rgb(0x999999),
    };
}

Palette indigoPalette() {
    return {
        .formBackground = rgb(0xF2F5FC),
        .text = rgb(0x1D2440),
        .muted = rgb(0x4F5A78),
        .headingText = rgb(0x2F3B8F),
        .disabledText = rgb(0x7F89A3),
        .fieldBackground = rgb(0xFFFFFF),
        .fieldBorder = rgb(0x98A2BC),
        .readonlyBackground = rgb(0xEEF1F7),
        .border = rgb(0xD7DCE8),
        .borderStrong = rgb(0xB3BCCF),
        .focus = rgb(0x4B5FD6),
        .link = rgb(0x3343B0),
        .selected = rgb(0xDFE4FA),
        .hover = rgb(0xEDF0FA),
        .success = rgb(0x1E8E5A),
        .danger = rgb(0xB4444A),
        .fieldButtonTop = rgb(0xF7F9FF),
        .fieldButtonBottom = rgb(0xE2E7F6),
        .fieldButtonHoverTop = rgb(0xFFFFFF),
        .fieldButtonHoverBottom = rgb(0xD4DCF4),
        .buttonFaceBottom = rgb(0xE8ECF6),
        .buttonBorder = rgb(0xA9B2C7),
        .buttonBorderBottom = rgb(0x8A94AD),
        .buttonHoverTop = rgb(0xFFFFFF),
        .buttonHoverBottom = rgb(0xDDE3F8),
        .buttonHoverBorder = rgb(0x4B5FD6),
        .buttonDownTop = rgb(0xD9E0F8),
        .buttonDownBottom = rgb(0xC6D0F1),
        .buttonDownBorder = rgb(0x3C4EC0),
        .buttonPrimaryTop = rgb(0x5262DF),
        .buttonPrimaryBottom = rgb(0x3E4FC9),
        .buttonPrimaryBorder = rgb(0x3A49B8),
        .buttonPrimaryBorderBottom = rgb(0x2F3C98),
        .primaryText = rgb(0xFFFFFF),
        .buttonDisabledFace = rgb(0xF1F3F8),
        .buttonDisabledBorder = rgb(0xD6DBE7),
        .tabBackground = rgb(0xE7EBF5),
        .tabBorder = rgb(0xAEB8CD),
        .tableHeader = rgb(0xEEF1F9),
        .tableGrid = rgb(0xD6DBE8),
        .tableBorder = rgb(0xA4ADC3),
        .tableAlternate = rgb(0xF9FAFD),
    };
}

/// Бирюза: морская гамма, светлая кнопка по умолчанию с тёмным текстом.
Palette tealPalette() {
    return {
        .formBackground = rgb(0xECF5F5),
        .text = rgb(0x12302F),
        .muted = rgb(0x42605F),
        .headingText = rgb(0x0B5B61),
        .disabledText = rgb(0x798E8E),
        .fieldBackground = rgb(0xFFFFFF),
        .fieldBorder = rgb(0x8FA6A7),
        .readonlyBackground = rgb(0xE9F1F2),
        .border = rgb(0xD3E1E1),
        .borderStrong = rgb(0xA9BCBC),
        .focus = rgb(0x0E8F98),
        .link = rgb(0x09626A),
        .selected = rgb(0xD2EFF1),
        .hover = rgb(0xE6F2F3),
        .success = rgb(0x0F8A62),
        .danger = rgb(0xB14B45),
        .fieldButtonTop = rgb(0xF5FBFB),
        .fieldButtonBottom = rgb(0xDDECEE),
        .fieldButtonHoverTop = rgb(0xFFFFFF),
        .fieldButtonHoverBottom = rgb(0xCFE9EB),
        .buttonFaceBottom = rgb(0xE4EFEF),
        .buttonBorder = rgb(0xA3B7B8),
        .buttonBorderBottom = rgb(0x879C9D),
        .buttonHoverTop = rgb(0xFFFFFF),
        .buttonHoverBottom = rgb(0xD6EEEF),
        .buttonHoverBorder = rgb(0x0E8F98),
        .buttonDownTop = rgb(0xD1ECEE),
        .buttonDownBottom = rgb(0xBEE0E2),
        .buttonDownBorder = rgb(0x0A737B),
        .buttonPrimaryTop = rgb(0x1FA9B0),
        .buttonPrimaryBottom = rgb(0x149AA1),
        .buttonPrimaryBorder = rgb(0x0B767E),
        .buttonPrimaryBorderBottom = rgb(0x08626A),
        .primaryText = rgb(0x021B1D),
        .buttonDisabledFace = rgb(0xEDF3F3),
        .buttonDisabledBorder = rgb(0xD2DEDE),
        .tabBackground = rgb(0xE0EEEE),
        .tabBorder = rgb(0xA9BDBD),
        .tableHeader = rgb(0xEAF4F4),
        .tableGrid = rgb(0xD0E2E2),
        .tableBorder = rgb(0x9CB2B3),
        .tableAlternate = rgb(0xF7FBFB),
    };
}

/// Аква: светлый аквамарин со скриншота Pantone 14-4812 TCX Aqua Splash
/// (#87CED2).  Кнопка по умолчанию залита самим образцом, поэтому текст на
/// ней тёмный; кольцо фокуса и акцент оболочки — тот же оттенок на два тона
/// темнее (#2C8F97), иначе линия фокуса на белом поле не видна.
Palette aquaPalette() {
    return {
        .formBackground = rgb(0xF0F9FA),
        .text = rgb(0x0E2A2D),
        .muted = rgb(0x3D5E62),
        .headingText = rgb(0x10626B),
        .disabledText = rgb(0x6E8A8E),
        .fieldBackground = rgb(0xFFFFFF),
        .fieldBorder = rgb(0x86A6A9),
        .readonlyBackground = rgb(0xE7F2F3),
        .border = rgb(0xCFE3E5),
        .borderStrong = rgb(0xA3BEC1),
        .focus = rgb(0x2C8F97),
        .link = rgb(0x0C5F68),
        .selected = rgb(0xD9F0F2),
        .hover = rgb(0xE6F4F5),
        .success = rgb(0x14855C),
        .danger = rgb(0xAD4A44),
        .fieldButtonTop = rgb(0xF6FCFC),
        .fieldButtonBottom = rgb(0xDCEDEF),
        .fieldButtonHoverTop = rgb(0xFFFFFF),
        .fieldButtonHoverBottom = rgb(0xCDE9EC),
        .buttonFaceBottom = rgb(0xE3EFF0),
        .buttonBorder = rgb(0xA1B9BC),
        .buttonBorderBottom = rgb(0x86A0A3),
        .buttonHoverTop = rgb(0xFFFFFF),
        .buttonHoverBottom = rgb(0xD4EEF0),
        .buttonHoverBorder = rgb(0x2C8F97),
        .buttonDownTop = rgb(0xCFEAED),
        .buttonDownBottom = rgb(0xBCDFE2),
        .buttonDownBorder = rgb(0x1D7A82),
        .buttonPrimaryTop = rgb(0x87CED2),
        .buttonPrimaryBottom = rgb(0x6FBEC6),
        .buttonPrimaryBorder = rgb(0x4E9FA8),
        .buttonPrimaryBorderBottom = rgb(0x3C8892),
        .primaryText = rgb(0x06272A),
        .buttonDisabledFace = rgb(0xECF3F4),
        .buttonDisabledBorder = rgb(0xD0E0E2),
        .tabBackground = rgb(0xDCEDEF),
        .tabBorder = rgb(0xA6C0C3),
        .tableHeader = rgb(0xE8F4F5),
        .tableGrid = rgb(0xCFE1E3),
        .tableBorder = rgb(0x9AB5B8),
        .tableAlternate = rgb(0xF8FCFC),
    };
}

/// Изумруд: сочный зелёный акцент на прохладном светлом фоне.
Palette emeraldPalette() {
    return {
        .formBackground = rgb(0xEEF6ED),
        .text = rgb(0x17291C),
        .muted = rgb(0x45614D),
        .headingText = rgb(0x145C38),
        .disabledText = rgb(0x7A8F7A),
        .fieldBackground = rgb(0xFFFFFF),
        .fieldBorder = rgb(0x93A79A),
        .readonlyBackground = rgb(0xE8F1EA),
        .border = rgb(0xD1E2D5),
        .borderStrong = rgb(0xA6B9AA),
        .focus = rgb(0x1C9159),
        .link = rgb(0x11633E),
        .selected = rgb(0xD4F0E1),
        .hover = rgb(0xE8F4EC),
        .success = rgb(0x1A8A55),
        .danger = rgb(0xB54A44),
        .fieldButtonTop = rgb(0xF6FBF8),
        .fieldButtonBottom = rgb(0xDFEDE4),
        .fieldButtonHoverTop = rgb(0xFFFFFF),
        .fieldButtonHoverBottom = rgb(0xD0E9D9),
        .buttonFaceBottom = rgb(0xE4EFE7),
        .buttonBorder = rgb(0xA2B7A8),
        .buttonBorderBottom = rgb(0x869C8C),
        .buttonHoverTop = rgb(0xFFFFFF),
        .buttonHoverBottom = rgb(0xD9EFDF),
        .buttonHoverBorder = rgb(0x1C9159),
        .buttonDownTop = rgb(0xD3ECDD),
        .buttonDownBottom = rgb(0xC1E1CF),
        .buttonDownBorder = rgb(0x147347),
        .buttonPrimaryTop = rgb(0x34B87A),
        .buttonPrimaryBottom = rgb(0x23A468),
        .buttonPrimaryBorder = rgb(0x137A4B),
        .buttonPrimaryBorderBottom = rgb(0x0F623D),
        .primaryText = rgb(0x062117),
        .buttonDisabledFace = rgb(0xECF3ED),
        .buttonDisabledBorder = rgb(0xD0DED3),
        .tabBackground = rgb(0xDFEDE2),
        .tabBorder = rgb(0xA7BCAB),
        .tableHeader = rgb(0xEAF4EC),
        .tableGrid = rgb(0xD1E3D7),
        .tableBorder = rgb(0x9CB3A2),
        .tableAlternate = rgb(0xF7FBF8),
    };
}

/// Янтарь: тёплый графит и янтарная кнопка по умолчанию на бумажном фоне.
Palette amberPalette() {
    return {
        .formBackground = rgb(0xF7F3EB),
        .text = rgb(0x2D2417),
        .muted = rgb(0x5E5241),
        .headingText = rgb(0x7A4A08),
        .disabledText = rgb(0x8F8371),
        .fieldBackground = rgb(0xFFFFFF),
        .fieldBorder = rgb(0xA49B8E),
        .readonlyBackground = rgb(0xF0ECE5),
        .border = rgb(0xDFD8CE),
        .borderStrong = rgb(0xB6AD9F),
        .focus = rgb(0xD07A12),
        .link = rgb(0x8A4F08),
        .selected = rgb(0xFBE5C2),
        .hover = rgb(0xF5EEE2),
        .success = rgb(0x3F8A4F),
        .danger = rgb(0xB2483F),
        .fieldButtonTop = rgb(0xFDFBF7),
        .fieldButtonBottom = rgb(0xEFE7DA),
        .fieldButtonHoverTop = rgb(0xFFFDF8),
        .fieldButtonHoverBottom = rgb(0xF8E8CB),
        .buttonFaceBottom = rgb(0xEFE9E1),
        .buttonBorder = rgb(0xB9B0A3),
        .buttonBorderBottom = rgb(0x9C9385),
        .buttonHoverTop = rgb(0xFFFDF8),
        .buttonHoverBottom = rgb(0xFBE8C8),
        .buttonHoverBorder = rgb(0xD07A12),
        .buttonDownTop = rgb(0xF7E6C9),
        .buttonDownBottom = rgb(0xEFD7AE),
        .buttonDownBorder = rgb(0xB4760B),
        .buttonPrimaryTop = rgb(0xFFC24D),
        .buttonPrimaryBottom = rgb(0xF0A11E),
        .buttonPrimaryBorder = rgb(0xD18B10),
        .buttonPrimaryBorderBottom = rgb(0xB6770B),
        .primaryText = rgb(0x33230A),
        .buttonDisabledFace = rgb(0xF2EFE9),
        .buttonDisabledBorder = rgb(0xDDD6CA),
        .tabBackground = rgb(0xEDE7DD),
        .tabBorder = rgb(0xBEB4A4),
        .tableHeader = rgb(0xF2EDE5),
        .tableGrid = rgb(0xDED5C7),
        .tableBorder = rgb(0xACA395),
        .tableAlternate = rgb(0xFAF7F2),
    };
}

/// Бордо: глубокая виноградная гамма на тёплом светлом фоне.
Palette winePalette() {
    return {
        .formBackground = rgb(0xF9F0F2),
        .text = rgb(0x2E1C22),
        .muted = rgb(0x5F4B51),
        .headingText = rgb(0x6F2439),
        .disabledText = rgb(0x938187),
        .fieldBackground = rgb(0xFFFFFF),
        .fieldBorder = rgb(0xA99BA0),
        .readonlyBackground = rgb(0xF2E9EB),
        .border = rgb(0xE3D7DA),
        .borderStrong = rgb(0xBCADB1),
        .focus = rgb(0xB23A57),
        .link = rgb(0x7E2541),
        .selected = rgb(0xF6DCE2),
        .hover = rgb(0xF6EBED),
        .success = rgb(0x2E8B62),
        .danger = rgb(0xA93B35),
        .fieldButtonTop = rgb(0xFCF8F9),
        .fieldButtonBottom = rgb(0xEEE2E5),
        .fieldButtonHoverTop = rgb(0xFFF9FA),
        .fieldButtonHoverBottom = rgb(0xF7DDE3),
        .buttonFaceBottom = rgb(0xF1E8EA),
        .buttonBorder = rgb(0xBCADB1),
        .buttonBorderBottom = rgb(0xA4969A),
        .buttonHoverTop = rgb(0xFFF9FA),
        .buttonHoverBottom = rgb(0xF7DFE4),
        .buttonHoverBorder = rgb(0xB23A57),
        .buttonDownTop = rgb(0xF4DDE3),
        .buttonDownBottom = rgb(0xEDCDD5),
        .buttonDownBorder = rgb(0x922744),
        .buttonPrimaryTop = rgb(0xB23A57),
        .buttonPrimaryBottom = rgb(0x8F2340),
        .buttonPrimaryBorder = rgb(0x7E1F38),
        .buttonPrimaryBorderBottom = rgb(0x69182D),
        .primaryText = rgb(0xFFFFFF),
        .buttonDisabledFace = rgb(0xF3EEEF),
        .buttonDisabledBorder = rgb(0xDCD2D4),
        .tabBackground = rgb(0xEEE4E6),
        .tabBorder = rgb(0xBFAFB3),
        .tableHeader = rgb(0xF6EDEF),
        .tableGrid = rgb(0xE2D5D8),
        .tableBorder = rgb(0xAB9CA0),
        .tableAlternate = rgb(0xFBF7F8),
    };
}

const std::vector<Theme>& themeList() {
    static const std::vector<Theme> list = {
        {QStringLiteral("1c"), QStringLiteral("1С"),
         QStringLiteral("Нейтральная гамма Конфигуратора: серый фон, белые поля, "
                        "синий фокус и серые табличные заголовки."),
         oneCPalette(), darkVariant(oneCPalette())},
        {QStringLiteral("indigo"), QStringLiteral("Индиго"),
         QStringLiteral("Холодная синяя гамма с плотным индиговым акцентом: белые поля, "
                        "спокойный фон, кнопка по умолчанию — с белым текстом."),
         indigoPalette(), darkVariant(indigoPalette())},
        {QStringLiteral("aqua"), QStringLiteral("Аква"),
         QStringLiteral("Светлый аквамарин Pantone 14-4812 TCX Aqua Splash (#87CED2): "
                        "почти белый фон, образец стоит на кнопке по умолчанию, текст "
                        "на ней тёмный."),
         aquaPalette(), darkVariant(aquaPalette())},
        {QStringLiteral("teal"), QStringLiteral("Бирюза"),
         QStringLiteral("Морская бирюза: свежий акцент и прохладный фон. Кнопка по "
                        "умолчанию светлая, с тёмным текстом."),
         tealPalette(), darkVariant(tealPalette())},
        {QStringLiteral("emerald"), QStringLiteral("Изумруд"),
         QStringLiteral("Спокойный зелёный с сочным изумрудным акцентом — самый "
                        "«природный» вариант, кнопка по умолчанию с тёмным текстом."),
         emeraldPalette(), darkVariant(emeraldPalette())},
        {QStringLiteral("amber"), QStringLiteral("Янтарь"),
         QStringLiteral("Тёплый графит и янтарь: бумажный фон, мягкие линии, янтарная "
                        "кнопка по умолчанию с тёмным текстом."),
         amberPalette(), darkVariant(amberPalette())},
        {QStringLiteral("wine"), QStringLiteral("Бордо"),
         QStringLiteral("Глубокий бордо на тёплом светлом фоне: сдержанно и заметно, "
                        "акцентная кнопка — с белым текстом."),
         winePalette(), darkVariant(winePalette())},
    };
    return list;
}

Palette& active() {
    static Palette palette = themeList().front().light;
    return palette;
}

QString& activeId() {
    static QString id = themeList().front().id;
    return id;
}

Appearance& activeAppearance() {
    static Appearance value = Appearance::Light;
    return value;
}

/// Выбор оформления, сделанный в этом запуске: нужен, если настройки не
/// сохраняются (портативный запуск, запрет записи).
Appearance& sessionAppearance() {
    static Appearance value = Appearance::Light;
    return value;
}

bool& sessionAppearanceSet() {
    static bool value = false;
    return value;
}

/// Пересчитывает активную палитру из текущей гаммы и выбранного оформления.
void syncActive() {
    const Theme* theme = findTheme(activeId());
    const Theme& current = theme != nullptr ? *theme : themeList().front();
    active() = activeAppearance() == Appearance::Dark ? current.dark : current.light;
}

/// Выбор, сделанный в этом запуске.  Нужен, если ни пользовательский, ни
/// портативный файл настроек недоступны: интерфейс всё равно показывает
/// выбранную гамму, даже когда запомнить её на диск не удалось.
QString& sessionThemeId() {
    static QString id;
    return id;
}

/// Портативные сборки распаковывают в произвольный каталог: если AppData
/// недоступен (портативный запуск, политики Windows, песочница), гамма
/// хранится рядом с исполняемым файлом.
QString portableSettingsPath() {
    return QCoreApplication::applicationDirPath() + QStringLiteral("/v8designer.ini");
}

bool knownTheme(const QString& id) {
    return findTheme(id) != nullptr;
}

} // namespace

const std::vector<Theme>& themes() {
    return themeList();
}

const Theme* findTheme(const QString& id) {
    for (const Theme& theme : themeList()) {
        if (theme.id == id) {
            return &theme;
        }
    }
    return nullptr;
}

QString defaultThemeId() {
    return themeList().front().id;
}

const Palette& activePalette() {
    return active();
}

const Theme& currentTheme() {
    const Theme* theme = findTheme(activeId());
    return theme != nullptr ? *theme : themeList().front();
}

bool setTheme(const QString& id) {
    const Theme* theme = findTheme(id);
    if (theme == nullptr) {
        return false;
    }
    activeId() = theme->id;
    syncActive();
    return true;
}

Appearance appearance() {
    return activeAppearance();
}

void setAppearance(Appearance mode) {
    activeAppearance() = mode;
    syncActive();
}

QString savedThemeId() {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    const QString id = stored.value(QStringLiteral("appearance/formTheme")).toString();
    if (knownTheme(id)) {
        return id;
    }

    QSettings portable(portableSettingsPath(), QSettings::IniFormat);
    const QString portableId = portable.value(QStringLiteral("appearance/formTheme")).toString();
    if (knownTheme(portableId)) {
        return portableId;
    }

    return knownTheme(sessionThemeId()) ? sessionThemeId() : defaultThemeId();
}

void saveThemeAsDefault(const QString& id) {
    if (!knownTheme(id)) {
        return;
    }
    sessionThemeId() = id;

    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    stored.setValue(QStringLiteral("appearance/formTheme"), id);
    stored.sync();
    if (stored.status() == QSettings::NoError) {
        return;
    }

    // AppData недоступен — портативный режим: файл рядом с программой.
    QSettings portable(portableSettingsPath(), QSettings::IniFormat);
    portable.setValue(QStringLiteral("appearance/formTheme"), id);
    portable.sync();
}

Appearance savedAppearance() {
    if (sessionAppearanceSet()) {
        return sessionAppearance();
    }

    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    QString value = stored.value(QStringLiteral("appearance/mode")).toString();
    if (value.isEmpty()) {
        QSettings portable(portableSettingsPath(), QSettings::IniFormat);
        value = portable.value(QStringLiteral("appearance/mode")).toString();
    }
    if (value == QStringLiteral("dark")) {
        return Appearance::Dark;
    }
    if (value == QStringLiteral("light")) {
        return Appearance::Light;
    }

    // Настройки ещё не выбраны — идём за системой: в Windows 11 приложение
    // должно открыться в той же теме, что и Проводник.
    if (QGuiApplication::instance() != nullptr &&
        QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark) {
        return Appearance::Dark;
    }
    return Appearance::Light;
}

void saveAppearance(Appearance mode) {
    sessionAppearance() = mode;
    sessionAppearanceSet() = true;
    const QString value = mode == Appearance::Dark ? QStringLiteral("dark")
                                                   : QStringLiteral("light");

    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    stored.setValue(QStringLiteral("appearance/mode"), value);
    stored.sync();
    if (stored.status() == QSettings::NoError) {
        return;
    }

    QSettings portable(portableSettingsPath(), QSettings::IniFormat);
    portable.setValue(QStringLiteral("appearance/mode"), value);
    portable.sync();
}

namespace style {

void ensureFormFonts() {
    static const bool registered = []() {
        // База шрифтов offscreen-платформы — только приложенные к приложению
        // файлы, а рисовать форму нужно тем же шрифтом, что и окно клиента.
        const QStringList families = QFontDatabase::families();
        if (families.contains(QStringLiteral("Arial"))) {
            return true;
        }
        // Arial лежит в каталоге шрифтов Windows: обычное, полужирное, курсив
        // и полужирный курсив.
        const QDir fontsDir(
            qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows")) +
            QStringLiteral("/Fonts"));
        for (const char* file : {"arial.ttf", "arialbd.ttf", "ariali.ttf",
                                 "arialbi.ttf"}) {
            const QString path = fontsDir.filePath(QString::fromLatin1(file));
            if (QFile::exists(path)) {
                QFontDatabase::addApplicationFont(path);
            }
        }
        return true;
    }();
    (void)registered;
}

} // namespace style

} // namespace v8::formui
