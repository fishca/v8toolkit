#pragma once

#include <QColor>
#include <QFont>
#include <QString>
#include <QStringList>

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
    /// «Вкладка» открытого верхнего пункта меню: заметнее selection (акцент
    /// 28 % вместо 10 %), чтобы пункт читался как продолжение выпадающего
    /// списка, а не как лёгкая подсветка наведения.
    QColor menuActive;
    QColor danger;
    QColor success;
};

/// Пересчитывает роли из текущей гаммы formui и её светлой/тёмной половины.
void refresh();

/// Стили Qt Widgets, доступные в этой сборке (`Fusion`, `windows11`, …).
QStringList interfaceStyles();

/// Человеческое имя стиля для меню.
QString interfaceStyleLabel(const QString& id);

/// Текущий стиль приложения (имя объекта QStyle, в нижнем регистре).
QString currentInterfaceStyle();

/// Стиль платформы, зафиксированный при первом обращении (до переключений).
QString platformInterfaceStyle();

/// Сохранённый пользователем стиль; пусто — стиль платформы.
QString savedInterfaceStyle();

/// Сохранён ли стиль вообще (явный «системный» хранится как пустое значение
/// и тоже считается сохранённым: так первый запуск можно оформить по-своему,
/// не перебивая выбор пользователя).
bool hasSavedInterfaceStyle();

/// Стиль для нового профиля (до первого сохранённого выбора): Qlementine,
/// если он собран, иначе пусто — стиль платформы.
QString defaultInterfaceStyle();

/// Переключает стиль Qt и заново накладывает палитру/таблицу стилей оболочки.
/// `id` пустой — вернуть стиль платформы, зафиксированный при старте.
void applyInterfaceStyle(const QString& id, bool persist);

/// «Нативный вид»: палитра оболочки остаётся, но QSS не применяется —
/// контролы рисует выбранный стиль Qt.  Позволяет увидеть разницу стилей.
bool nativeViewEnabled();
bool savedNativeView();
void setNativeView(bool enabled, bool persist);

/// Высота строки дерева метаданных в пикселях (18–44, по умолчанию 26).
/// QSS меняет только отступы текста, а высоту строки задаёт делегат дерева.
int treeRowHeight();
int savedTreeRowHeight();
void setTreeRowHeight(int pixels, bool persist);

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
