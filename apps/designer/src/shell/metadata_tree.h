#pragma once

#include <QTreeWidget>

namespace v8::shell {

/// Дерево объектов метаданных.
///
/// Штатный маркер раскрытия Qt рисует через подэлемент `QTreeView::branch`,
/// а таблица стилей оболочки задаёт этому подэлементу прозрачный фон — вместе
/// с фоном пропадает и стрелка.  Ветка с тремя справочниками выглядела так же,
/// как пустая.  Поэтому маркер рисуется здесь: шеврон слева от иконки, вниз —
/// узел раскрыт, вправо — свёрнут; у листьев маркера нет.
///
/// Место и размер ячейки берутся из `visualRect`, то есть из той же раскладки,
/// по которой Qt обрабатывает клик, поэтому раскрыватель остаётся кликабельным.
class MetadataTree : public QTreeWidget {
public:
    explicit MetadataTree(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
};

} // namespace v8::shell
