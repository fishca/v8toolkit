#pragma once

#include <QTreeWidget>

#include "form_design_common.h"

/// Палитра элементов конструктора формы.  Двойной клик/Enter добавляет
/// элемент, перетаскивание на холст передаёт MIME-полезную нагрузку.
class ElementPalette : public QTreeWidget {
    Q_OBJECT

public:
    explicit ElementPalette(QWidget* parent = nullptr);

signals:
    void addRequested(int type, int fieldKind, int buttonKind);

protected:
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void addElement(QTreeWidgetItem* category, const QString& title,
                    v8::formdesign::ui::PaletteEntry entry);
    void handleActivated(QTreeWidgetItem* item);
};
