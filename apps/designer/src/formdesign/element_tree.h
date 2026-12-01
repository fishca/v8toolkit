#pragma once

#include <QTreeWidget>

#include "v8/formdesign/form_document.h"

/// Дерево структуры формы.  Показывает вложенность групп и таблиц, служит
/// вторым способом выделения и даёт команды добавления/перемещения через
/// контекстное меню.
class ElementTree : public QTreeWidget {
    Q_OBJECT

public:
    explicit ElementTree(QWidget* parent = nullptr);

    void setDocument(const v8::formdesign::FormDocument& document);
    void selectElement(const QString& id);
    QString selectedId() const;

signals:
    void selected(const QString& id);
    void actionRequested(const QString& id, const QString& action);

private:
    void rebuild();
    void addItem(QTreeWidgetItem* parent, const v8::formdesign::Element& element);
    void showMenu(const QPoint& position);
    void handleSelection();
    QTreeWidgetItem* itemById(const QString& id) const;

    const v8::formdesign::FormDocument* document_ = nullptr;
    QString selectedId_;
    bool updating_ = false;
};
