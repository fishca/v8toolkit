#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QLineEdit;
class QSpinBox;

/// Диалог плана обмена: имя, синоним, комментарий, длины кода и наименования,
/// признаки распределённой ИБ и регистрации расширений конфигурации.
class ExchangePlanDialog : public QDialog {
public:
    explicit ExchangePlanDialog(QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   int codeLength, int descriptionLength, bool distributedInfoBase,
                   bool includeConfigurationExtensions, const QStringList& content);
    void setEditMode(bool edit);

    QString name() const;
    QString synonym() const;
    QString comment() const;
    int codeLength() const;
    int descriptionLength() const;
    bool distributedInfoBase() const;
    bool includeConfigurationExtensions() const;
    QStringList content() const;

private:
    void updateEnabled();

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QSpinBox* codeLength_ = nullptr;
    QSpinBox* descriptionLength_ = nullptr;
    QCheckBox* distributedInfoBase_ = nullptr;
    QCheckBox* includeConfigurationExtensions_ = nullptr;
    QLineEdit* content_ = nullptr;
};
