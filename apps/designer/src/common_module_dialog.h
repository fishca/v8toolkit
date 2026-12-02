#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QLineEdit;

/// Диалог свойств общего модуля: имя, синоним, комментарий и флаги контекста.
class CommonModuleDialog final : public QDialog {
    Q_OBJECT

public:
    explicit CommonModuleDialog(QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   bool global, bool clientManaged, bool server, bool external,
                   bool clientOrdinary, bool serverCall, bool privileged, int returnValuesReuse);
    void setEditMode(bool edit);

    QString name() const;
    QString synonym() const;
    QString comment() const;
    bool global() const;
    bool clientManaged() const;
    bool server() const;
    bool external() const;
    bool clientOrdinary() const;
    bool serverCall() const;
    bool privileged() const;
    int returnValuesReuse() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QCheckBox* global_ = nullptr;
    QCheckBox* clientManaged_ = nullptr;
    QCheckBox* server_ = nullptr;
    QCheckBox* external_ = nullptr;
    QCheckBox* clientOrdinary_ = nullptr;
    QCheckBox* serverCall_ = nullptr;
    QCheckBox* privileged_ = nullptr;
    QComboBox* reuse_ = nullptr;
};
