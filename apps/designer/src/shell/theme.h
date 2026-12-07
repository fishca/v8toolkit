#pragma once

#include <QColor>
#include <QFont>
#include <QString>

class QWidget;

/// Оформление оболочки конфигуратора темой Qlementine.
///
/// Единственный источник цвета — тема Qlementine: нейтральные слои и акцент
/// берутся из неё (`Theme::makeLight`/`makeDark`), светлая/тёмная половина —
/// из оформления формы.  Таблицы стилей нет вовсе: стандартные контролы рисует
/// сам QStyle, собственные виджеты оболочки — этими токенами.  Глобальная QSS
/// поверх Qlementine нестабильна (реестр стиля, ADR-0116), поэтому цвета
/// передаются значениями, а подписи — ролями текста Qlementine, а не
/// селекторами.
namespace v8::shell {

struct Tokens {
    /// Фон окна: слой Main2 темы Qlementine.
    QColor window;
    /// Панели и карточки: слой Main1 (там же живут списки и деревья).
    QColor layer;
    /// Полотно рабочей области под вкладками: слой Main3.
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
    QColor menuActive;
    QColor danger;
    QColor success;
};

const Tokens& tokens();

/// Пересчитывает роли из текущей гаммы формы и её светлой/тёмной половины.
void refresh();

/// Ставит Qlementine стилем приложения и пересобирает его тему под текущую
/// гамму формы.  Без Qlementine в сборке оставляет стиль платформы: приложение
/// работает, но оболочка выглядит системной.
void apply();

/// Метрики темы, которые нужны собственной отрисовке оболочки.
int borderRadius();
int spacing();
int controlHeight();
int titleBarHeight();

/// Шрифт оболочки из темы Qlementine; `pixels` 0 — размер темы по умолчанию.
QFont font(int pixels = 0, bool semibold = false);

QString appearanceName();
QString themeDescription();

/// Имя действующего стиля интерфейса: для smoke-диагностики (`--print-style`).
QString currentInterfaceStyle();

/// Тёмная/светлая шапка окна Windows 11 (DWM).  На других платформах — no-op.
void applyWindowFrame(QWidget* window);

/// Высота строки дерева метаданных в пикселях (18–44, по умолчанию 26).
/// Высоту задаёт делегат дерева, а не оформление: QSS тут бессилен.
int treeRowHeight();
int savedTreeRowHeight();
void setTreeRowHeight(int pixels, bool persist);

} // namespace v8::shell
