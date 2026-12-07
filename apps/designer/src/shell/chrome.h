#pragma once

#include <QPushButton>
#include <QWidget>

class QLabel;
class QPaintEvent;

/// Собственные виджеты оболочки, которые рисуются темой Qlementine.
///
/// Стандартные контролы (кнопки, поля, меню, доки, деревья) рисует сам
/// Qlementine QStyle, поэтому здесь только то, чего в QSS-мире требовали
/// селекторы: шапка приложения, карточки панелей и главная кнопка команды.
/// Все цвета берутся из `shell::tokens()`, поэтому светлая и тёмная половины
/// меняются без перезапуска и без единой строки QSS.
namespace v8::shell {

/// Главная кнопка командной строки: заливка акцентом темы Qlementine.
class AccentButton : public QPushButton {
public:
    explicit AccentButton(const QString& text, QWidget* parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
};

/// Верхняя панель приложения: иконка, название, подпись и переключатель
/// светлой/тёмной половины.
class HeaderBar : public QWidget {
public:
    explicit HeaderBar(QWidget* parent = nullptr);

    void setSubtitle(const QString& text);
    QPushButton* themeButton() const { return themeButton_; }

    /// Перечитывает шрифты и цвета после смены гаммы или оформления.
    void refreshAppearance();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QLabel* title_ = nullptr;
    QLabel* subtitle_ = nullptr;
    QPushButton* themeButton_ = nullptr;
};

/// Карточка панели: слой Main1 со скруглением и тонкой рамкой темы.
class Card : public QWidget {
public:
    explicit Card(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
};

} // namespace v8::shell
