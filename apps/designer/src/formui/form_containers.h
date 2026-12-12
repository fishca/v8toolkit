#pragma once

#include <QColor>
#include <QStringList>
#include <QTabBar>
#include <QTabWidget>
#include <QWidget>

#include <vector>

#include "form_icons.h"

class QHBoxLayout;
class QVBoxLayout;

namespace v8::formui {

class Button;

/// Спрятанная в «Еще» команда: подпись, подсказка и пиктограмма — то, что
/// платформа показывает строкой меню.
struct OverflowCommand {
    QString title;
    QString tooltip;
    Glyph glyph = Glyph::None;
};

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
///
/// Переполнение — как у платформы (ADR-0150).  Кнопки стоят с зазором 9 px
/// (замер окна 8.3.27: «Добавить» 238…315, «Добавить билет» 331…445, то есть
/// между рамками 9 px).  Когда команды не помещаются, последние скрываются, а
/// «Еще» остаётся всегда: платформа уносит их в своё меню.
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

    /// Поля панели: по умолчанию 3 px слева и справа — так стоят кнопки
    /// панели таблицы внутри страницы.  Панель команд самой формы у платформы
    /// идёт вплотную к кромке листа: у клиента 8.3.27 кнопка по умолчанию
    /// занимает 224…385, а лист начинается с 224, то есть левое поле нулевое
    /// (ADR-0163).
    void setContentMargins(int left, int top, int right, int bottom);

    /// Кнопка «Еще» панели.  После её назначения панель считает минимальной
    /// шириной одну первую команду с хвостом, а всё, что не помещается, прячет:
    /// так же поступает платформа в узком окне, где часть команд уходит в
    /// «Еще» (ADR-0150).
    void setOverflowButton(Button* button);

    /// Подписи спрятанных в «Еще» команд — в порядке добавления.  У компактной
    /// группы стрелок подписи берутся из подсказок её кнопок.
    QStringList overflowTitles() const;

    /// Спрятанные в «Еще» команды с пиктограммами: из них платформа строит
    /// строки меню.  Подпись берётся у кнопки, а у пиктограммной — из
    /// подсказки; пиктограмма не переносится (у компактной группы стрелок её
    /// получает каждая кнопка).  Так у узкой панели таблицы «Заполнить
    /// полученными авансами и билетами» попадает в меню, а не пропадает
    /// (ADR-0212).
    std::vector<OverflowCommand> overflowCommands() const;

    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateOverflow();
    void setCommandVisible(QWidget* widget, bool visible);
    bool commandVisible(QWidget* widget) const;

    QHBoxLayout* layout_ = nullptr;
    /// Команды левой части панели — кнопки и компактные группы кнопок, то
    /// есть всё, что добавлено до растяжения.
    std::vector<QWidget*> commands_;
    Button* overflow_ = nullptr;
    /// Правая часть панели после растяжения: «Еще», «?», дополнения таблицы.
    /// Она не прячется никогда, иначе «Еще» исчезло бы вместе с командами.
    bool tail_ = false;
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

protected:
    void paintEvent(QPaintEvent* event) override;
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
