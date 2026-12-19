#pragma once

#include <QWidget>

#include "v8/metadata/object_view.h"

class QLabel;
class QListWidget;
class QStackedWidget;
class QTableWidget;

/// Палитра свойств объекта метаданных, доступная только для чтения и оформленная по 
/// аналогии с конфигуратором «1С»: слева — список разделов, справа — свойства выбранного 
/// раздела (ADR-0018). 
/// Данные поступают из `v8::metadata::cf::buildObjectView`, поэтому сам виджет не выполняет чтение файлов.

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
