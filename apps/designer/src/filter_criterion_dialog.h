#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QComboBox;
class QLineEdit;

/// Диалог критерия отбора: имя, синоним, комментарий, тип-справочник и
/// состав из ссылочных реквизитов.
class FilterCriterionDialog : public QDialog {
public:
    explicit FilterCriterionDialog(const QStringList& catalogs, QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   const QString& type, const QStringList& content);
    QString name() const;
    QString synonym() const;
    QString comment() const;
    QString type() const;
    QStringList content() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* type_ = nullptr;
    QLineEdit* content_ = nullptr;
};
