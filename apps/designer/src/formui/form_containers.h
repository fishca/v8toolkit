#pragma once

#include <QColor>
#include <QTabBar>
#include <QTabWidget>
#include <QWidget>

class QHBoxLayout;
class QVBoxLayout;

namespace v8::formui {

class Button;

/// Группа формы: рамка #b1b1b1, заголовок на линии рамки, треугольник
/// свёртывания.  По умолчанию — обычная рамка; setFrameVisible(false) даёт
/// «слабое выделение» 1С, setCollapsible(true) — свёртываемую группу.
class Group : public QWidget {
public:
    explicit Group(const QString& title = QString(), QWidget* parent = nullptr);

    void setFrameVisible(bool visible);
    bool isFrameVisible() const {
        return frameVisible_;
    }
    void setTitleVisible(bool visible);
    void setCollapsible(bool collapsible);
    void setCollapsed(bool collapsed);
    bool isCollapsed() const {
        return collapsed_;
    }
    /// Фон группы (`BackColor` формы): в 1С так выделена серая панель итогов
    /// «Состояние ЭДО».  Невалидный цвет — фон формы, без заливки.
    void setBackground(const QColor& color);

    /// Сюда добавляются строки и другие элементы группы.
    QVBoxLayout* contentLayout() const {
        return body_;
    }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void updateMargins();
    bool hasTitle() const;

    QString title_;
    bool frameVisible_ = true;
    bool titleVisible_ = true;
    bool collapsible_ = false;
    bool collapsed_ = false;
    QColor background_;
    QWidget* content_ = nullptr;
    QVBoxLayout* body_ = nullptr;
    QVBoxLayout* outer_ = nullptr;
};

/// Командная панель формы: белая полоса высотой 27 px с нижней линией и
/// плоскими кнопками команд.  Кнопки добавляются методом addButton, он же
/// переводит их в плоский вид, как это делает 1С.
class CommandBar : public QWidget {
public:
    explicit CommandBar(QWidget* parent = nullptr);

    void addButton(Button* button, bool flat = true);
    void addSeparator();
    void addStretch();
    /// Произвольный виджет в панели.  Нужен для «дополнений» таблицы: строки
    /// поиска «Поиск (Ctrl+F)» и кнопки управления поиском, которые платформа
    /// ставит справа от кнопок (ADR-0148).
    void addWidget(QWidget* widget);
    /// Промежуток между виджетами: у платформы строка поиска отстоит от кнопки
    /// поиска на 15 px, а та от «Еще» — на 20 px.
    void addSpacing(int pixels);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QHBoxLayout* layout_ = nullptr;
};

/// Полоса закладок страниц формы: плоская лента, как у платформы 1С.
/// Лента — верх «листа» страницы: она залита цветом листа, снизу идёт
/// линия-стык на всю ширину, открытую закладку выдают полужирная подпись и
/// акцентная полоса под ней.  Рамок и заливок у закладок нет.
class TabBar : public QTabBar {
public:
    explicit TabBar(QWidget* parent = nullptr);

    QSize tabSizeHint(int index) const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    int hovered_ = -1;
};

/// Страницы формы: закладки TabBar и панель с рамкой и светлым фоном формы.
class TabWidget : public QTabWidget {
public:
    explicit TabWidget(QWidget* parent = nullptr);
};

/// Горизонтальный разделитель-декорация.
class Separator : public QWidget {
public:
    explicit Separator(QWidget* parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
};

} // namespace v8::formui
