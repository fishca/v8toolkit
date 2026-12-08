#pragma once

#include <QTreeWidget>

#include "v8/formdesign/form_document.h"

class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QKeyEvent;
class QModelIndex;
class QPaintEvent;

/// Дерево структуры формы.  Показывает вложенность групп и таблиц, служит
/// вторым способом выделения и даёт команды правки жестами Конфигуратора 1С:
/// F2 — имя, Del — удалить, Ctrl+C/Ctrl+X/Ctrl+V — буфер обмена, Ctrl+D —
/// дублировать, перетаскивание строки — перенос в другую группу.
///
/// Дерево остаётся представлением: оно не меняет документ само, а сообщает
/// `actionRequested`/`renameRequested`/`moveRequested`, чтобы FormDesigner
/// сложил правку в undo-стек.
class ElementTree : public QTreeWidget {
    Q_OBJECT

public:
    explicit ElementTree(QWidget* parent = nullptr);

    void setDocument(const v8::formdesign::FormDocument& document);
    void selectElement(const QString& id);
    QString selectedId() const;

    /// Начинает правку имени выбранного элемента в строке дерева (F2 или
    /// пункт меню).  У корневой строки «Форма» имени нет — она пропускается.
    void beginRename();

    /// Прячет элементы, не подходящие под `needle`; родители совпадений
    /// остаются видимыми.  Пустая строка снимает фильтр.
    void setFilter(const QString& needle);
    QString filter() const {
        return filter_;
    }
    /// Выбирает первый видимый элемент, подходящий под фильтр.
    bool selectFirstMatch();

signals:
    void selected(const QString& id);
    void actionRequested(const QString& id, const QString& action);
    void renameRequested(const QString& id, const QString& name);
    /// Дерево само сняло фильтр, чтобы показать выбранный элемент: поле поиска
    /// должно очиститься следом, иначе текст фильтра расходится с деревом.
    void filterReset();
    /// Элемент `id` переносят в контейнер `parentId` (пусто — корень формы)
    /// на позицию `index`; -1 — в конец контейнера.
    void moveRequested(const QString& id, const QString& parentId, int index);

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void startDrag(Qt::DropActions supportedActions) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    struct DropTarget {
        QString parentId;
        int index = -1;
        bool valid = false;
        QTreeWidgetItem* item = nullptr;
        QAbstractItemView::DropIndicatorPosition position =
            QAbstractItemView::OnViewport;
    };

    void rebuild();
    void addItem(QTreeWidgetItem* parent, const v8::formdesign::Element& element);
    void showMenu(const QPoint& position);
    void handleSelection();
    QTreeWidgetItem* itemById(const QString& id) const;

    /// Завершает правку имени из делегата строки: отдаёт имя наружу, не меняя
    /// текст строки (после успешной команды дерево пересоберётся из модели).
    void finishRename(const QModelIndex& index, const QString& name);
    friend class ElementNameDelegate;

    bool matchesFilter(const QTreeWidgetItem* item) const;
    bool applyFilter(QTreeWidgetItem* item);
    bool canDrop(const QString& id, const QString& parentId) const;
    DropTarget targetAt(const QPoint& position) const;
    void updateDropHint(const DropTarget& target);
    void clearDropHint();

    const v8::formdesign::FormDocument* document_ = nullptr;
    QString selectedId_;
    QString filter_;
    bool updating_ = false;

    QTreeWidgetItem* dropItem_ = nullptr;
    QAbstractItemView::DropIndicatorPosition dropPosition_ =
        QAbstractItemView::OnViewport;
    bool dropValid_ = false;
};
