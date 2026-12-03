#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Диалог создания новой управляемой формы в выгрузке конфигурации.
/// Выгрузка выбирается отдельно: v8designer не пишет метаданные формы в
/// `.1CD` напрямую, поэтому исходником служит каталог `DumpConfigToFiles`.
class FormCreateDialog final : public QDialog {
public:
    explicit FormCreateDialog(const QString& catalogName, QWidget* parent = nullptr);

    QString dumpPath() const;
    QString formName() const;
    QString synonym() const;

private:
    QLineEdit* dump_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
};
