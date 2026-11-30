#pragma once

#include <QWidget>

#include "v8/metadata/object_view.h"

class QLabel;
class QListWidget;
class QStackedWidget;
class QTableWidget;

/// Read-only property palette of a metadata object, laid out like the 1C
/// configurator: the list of sections on the left, the properties of the
/// selected section on the right (ADR-0018).  The data comes from
/// v8::metadata::cf::buildObjectView, so the widget never reads files itself.
class ObjectPalette : public QWidget {
public:
    explicit ObjectPalette(QWidget* parent = nullptr);

    /// Shows the palette of one object; an empty view clears it.
    void setView(const v8::metadata::cf::ObjectView& view);
    /// Дерево ничего не выбрало: палитра показывает приглашение.
    void clear();

    /// Перекрашивает подписи после смены светлой/тёмной темы.
    void refreshAppearance();

private:
    void addTableRow(QTableWidget* table, const v8::metadata::cf::PropertyRow& row, int depth);
    void showSection(int index);

    QLabel* title_ = nullptr;
    QLabel* badge_ = nullptr;
    QLabel* subtitle_ = nullptr;
    QLabel* placeholder_ = nullptr;
    QListWidget* sections_ = nullptr;
    QStackedWidget* pages_ = nullptr;
};
