#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QLineEdit;

/// Диалог создания новой управляемой формы объекта конфигурации (справочника
/// или документа): в выгрузке конфигурации или прямо в базе.  Выгрузка
/// выбирается отдельно: v8designer не пишет метаданные формы в `.1CD` через
/// Конфигуратор, поэтому исходником служит каталог `DumpConfigToFiles`.
class FormCreateDialog final : public QDialog {
public:
    explicit FormCreateDialog(const QString& objectName, bool databaseMode = false,
                              QWidget* parent = nullptr);

    QString dumpPath() const;
    QString formName() const;
    QString synonym() const;
    /// В режиме базы: необязательная существующая форма-образец.
    QString sourceForm() const;
    /// В режиме базы: применить форму к CONFIG сразу, без Конфигуратора.
    bool applyImmediately() const;

private:
    QLineEdit* dump_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* source_ = nullptr;
    QCheckBox* apply_ = nullptr;
    bool databaseMode_ = false;
};
