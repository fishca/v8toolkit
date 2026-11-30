#pragma once

#include <QString>
#include <QWidget>

class QScrollArea;
class QShowEvent;

namespace v8::formui {

class Label;

/// Галерея элементов управления формы: все контролы библиотеки на одной
/// странице, чтобы вид можно было проверить и обсудить до того, как они
/// начнут использоваться в конструкторе форм.
///
/// Сверху — выбор гаммы: страница пересоздаётся с палитрой выбранной темы,
/// а «Сделать основной» запоминает её для следующих запусков.
class ControlGallery : public QWidget {
    Q_OBJECT

public:
    explicit ControlGallery(QWidget* parent = nullptr);

    /// Пересобирает страницу после смены светлой/тёмной темы извне.
    void refreshAppearance();

signals:
    /// Пользователь выбрал другую гамму или светлую/тёмную тему: окно
    /// перекрашивает оболочку и другие открытые формы.
    void themeChanged();
    void appearanceChanged();

protected:
    void showEvent(QShowEvent* event) override;

private:
    void buildPage();
    void rebuild();
    void selectTheme(const QString& id);
    void updateMainThemeLabel();

    QScrollArea* scroll_ = nullptr;
    Label* mainThemeLabel_ = nullptr;
    QWidget* focusTarget_ = nullptr;
    int scrollPosition_ = 0;
};

} // namespace v8::formui
