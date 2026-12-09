#pragma once

#include <QLineEdit>
#include <QPushButton>
#include <QWidget>

class QLabel;
class QKeyEvent;
class QPaintEvent;

/// Собственные виджеты оболочки, которые рисуются темой Qlementine.
///
/// Стандартные контролы (кнопки, поля, меню, доки, деревья) рисует сам
/// Qlementine QStyle, поэтому здесь только то, чего в QSS-мире требовали
/// селекторы: шапка приложения, карточки панелей, разделитель и главная кнопка
/// команды.  Цвета собственной отрисовки берутся из `shell::tokens()`, подписи —
/// из ролей текста Qlementine: светлая и тёмная половины меняются без
/// перезапуска и без единой строки QSS.
namespace v8::shell {

/// Роль подписи оболочки: кегль, начертание и цвет задаёт тема Qlementine.
enum class LabelRole {
    /// H4: заголовок экрана, документа или панели.
    Title,
    /// H5: заголовок раздела внутри панели.
    Section,
    /// Subtitle: пояснение второго плана — подсказки, счётчики, статусы.
    Hint,
};

/// Подпись с ролью текста Qlementine.  Стиль роли (шрифт и цвет) приходит из
/// темы и сам обновляется при смене светлой/тёмной половины: подпись не
/// хранит ни цвета, ни QSS.
QLabel* label(const QString& text, LabelRole role, QWidget* parent = nullptr);

/// Пояснение второго плана — то, что в диалогах и панелях раньше красил
/// селектор `#contentHint`: мелкий шрифт цвета Secondary темы Qlementine.
QLabel* hintLabel(const QString& text, QWidget* parent = nullptr);

/// Поле поиска по дереву: ищет по мере ввода, очищается по Esc.  Enter и
/// textChanged обрабатывает владелец дерева — виджет только единообразно
/// оформлен и не оставляет в поле фокус после Esc.
class TreeFilterEdit : public QLineEdit {
public:
    explicit TreeFilterEdit(const QString& placeholder, QWidget* parent = nullptr);

protected:
    void keyPressEvent(QKeyEvent* event) override;
};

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

/// Горизонтальная линия-разделитель цвета рамки темы.
class Separator : public QWidget {
public:
    explicit Separator(QWidget* parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
};

} // namespace v8::shell
