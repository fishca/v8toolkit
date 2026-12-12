#pragma once

#include <QRect>
#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

#include "form_icons.h"

namespace v8::formui {

/// Пункт выпадающего меню платформы: пиктограмма, подпись, сочетание клавиш,
/// подменю, выключенность и разделитель группы перед пунктом.
struct MenuItem {
    QString title;
    /// Сочетание клавиш справа: у платформы оно набрано серым и прижато к
    /// правой кромке («Ins», «Ctrl+Alt+F», «F1»).
    QString shortcut;
    Glyph glyph = Glyph::None;
    /// Пункт раскрывает подменю — справа от подписи стоит треугольник.
    bool submenu = false;
    bool enabled = true;
    /// Перед пунктом идёт линия-разделитель группы.
    bool separatorBefore = false;
};

/// Стандартные команды меню «Еще» панели списка.  В записи формы их нет:
/// платформа достраивает панель списка и её меню сама.  Состав, порядок,
/// разделители и сочетания клавиш сняты со снимка окна клиента 8.3.27 при
/// 100 % (меню «Еще» формы списка авансовых отчетов, ADR-0204, ADR-0212):
/// «Создать» … «Справка» подряд, как в меню платформы.
std::vector<MenuItem> standardPanelMenuItems();

/// Стандартные команды меню «Еще» панели самой формы: платформа достраивает
/// их сама, в записи формы их нет.  Снято со снимка окна клиента 8.3.27 при
/// 100 % — меню «Еще» панели формы документа авансового отчёта (ADR-0213):
/// «Перечитать», «Скопировать», «Пометить на удаление / Снять пометку»,
/// «Отменить проведение» и «Показать в списке».  `document` — форма документа:
/// только у документа платформа показывает «Отменить проведение».
std::vector<MenuItem> standardFormPanelMenuLeading(bool document);

/// Хвост меню панели формы — стандартные команды, которые платформа ставит
/// после объявленных (ADR-0213): «Органайзер», «Изменить состав дополнительных
/// реквизитов», «Присоединить файлы», «Файлы», «Изменить форму…», «Справка».
std::vector<MenuItem> standardFormPanelMenuTrailing();

/// Стандартные команды группы `<CommandSource>Item.<Таблица></CommandSource>`
/// панели таблицы — «Скопировать» … «Вывести список…» (ADR-0213).  Платформа
/// раскрывает группу в меню на её месте в записи, а кнопки перемещения
/// («Переместить вверх/вниз») объявлены внутри группы и идут следом.
std::vector<MenuItem> standardTableMenuItems();

/// Сочетание клавиш стандартной команды платформы по её пути
/// (`Form.Item.Таблица.StandardCommand.Add`): у клиента 8.3.27 «Добавить» —
/// Ins, «Переместить вверх» — Ctrl+Shift+Up, «Удалить» — Del (ADR-0213).
/// Пустая строка — у команды сочетания нет.
QString platformCommandShortcut(const QString& commandName);

/// Выпадающее меню команд 1С: белая панель в рамке `menuBorder`, строки 30 px,
/// пиктограмма 16 px на 19 px от левой кромки, подпись с 46, сочетание клавиш
/// прижато к правой кромке за 31 px, подменю — треугольником за 15 px,
/// разделитель группы — линией `menuSeparator` (2 px отступа сверху и 1 снизу),
/// строка под курсором залита `menuHighlight`.
///
/// Метрики сняты со снимка меню «Еще» панели списка в окне клиента 8.3.27 при
/// 100 % (ADR-0212): высота меню 781 px при 25 пунктах и 7 разделителях,
/// подсветка первой строки — строки 2…30, подпись начинается на 46, «Ins»
/// кончается на 359 при ширине меню 390, треугольник — на 368…375.
///
/// Меню — окно `Qt::Popup`: щелчок мимо и Esc его закрывают, как у платформы.
/// Пункт, который раскрывает подменю, стрелку рисует, но состав подменю не
/// строит — его команды платформа достраивает по данным, которых в записи
/// формы нет.
class MenuPopup : public QWidget {
public:
    explicit MenuPopup(QWidget* parent = nullptr);

    void setItems(std::vector<MenuItem> items);
    const std::vector<MenuItem>& items() const {
        return items_;
    }

    /// Открыть меню у кнопки: левый край меню — левый край кнопки, низ — на
    /// 2 px ниже кнопки; если меню не влезает в экран, оно раскрывается вверх
    /// и прижимается к краю.
    void popupAt(QWidget* anchor);

    /// Строка пункта в координатах меню; пустой прямоугольник — пункта нет.
    QRect itemRect(int index) const;
    /// Строка разделителя перед пунктом; пустой прямоугольник — разделителя нет.
    QRect separatorRect(int index) const;
    /// Высота строки меню: у платформы 30 px.
    int rowHeight() const;

    int focusIndex() const {
        return focus_;
    }
    void setFocusIndex(int index);

    QSize sizeHint() const override;

    /// Пункт выбран щелчком или клавишей.  Действий у меню превью нет:
    /// команда 1С выполняет код, которого в форме нет.  Обработчик — обычная
    /// функция, а не сигнал Qt: у контролов `formui` нет `Q_OBJECT`, и moc для
    /// них не генерируется.
    std::function<void(int)> onTriggered;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    int itemAt(const QPoint& position) const;
    void updateFocus(int index);
    /// Строка пункта внутри панели без рамки: начало — после рамки и отступов.
    QRect itemRectInBody(int index) const;
    /// Смещение строки пункта от верхней кромки меню.
    int bodyOffset(int index) const;
    /// Ширина колонки сочетаний клавиш: 0 — ни у одного пункта их нет.
    int shortcutColumnWidth() const;
    /// Есть ли в меню пункты с подменю.
    bool hasSubmenu() const;

    std::vector<MenuItem> items_;
    int focus_ = 0;
};

} // namespace v8::formui
