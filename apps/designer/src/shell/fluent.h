#pragma once

#include <QColor>
#include <QFont>
#include <QString>

class QWidget;

/// Оформление оболочки конфигуратора в духе Windows 11 / Fluent 2.
///
/// Цветовые роли оболочки нейтральные, а акцент берётся из активной гаммы
/// формы: инструмент и открытые формы остаются одним продуктом.  Светлая и
/// тёмная половины — это два набора нейтральных слоёв, а не инверсия.
namespace v8::shell {

struct Tokens {
    QColor window;
    QColor layer;
    QColor layerAlt;
    QColor text;
    QColor secondary;
    QColor tertiary;
    QColor stroke;
    QColor controlStroke;
    QColor controlFill;
    QColor controlHover;
    QColor accent;
    QColor accentHover;
    QColor accentPressed;
    QColor onAccent;
    QColor selection;
    QColor danger;
    QColor success;
};

/// Пересчитывает роли из текущей гаммы formui и её светлой/тёмной половины.
void refresh();

const Tokens& tokens();

/// Шрифт оболочки: та же гарнитура, что у форм, но с шагом типографики
/// Windows 11 (28 — заголовок страницы, 14 — тело, 12 — подпись).
QFont font(int pixels = 14, bool semibold = false);

/// Таблица стилей оболочки.  Селекторы привязаны к именам объектов окна,
/// чтобы не перекрасить контролы внутри открытых форм.
QString styleSheet();

/// Применяет палитру, шрифт и таблицу стилей ко всему приложению.
void apply();

/// Тёмная/светлая шапка окна Windows 11 (DWM).  На других платформах — no-op.
void applyWindowFrame(QWidget* window);

QString appearanceName();
QString themeDescription();

} // namespace v8::shell
