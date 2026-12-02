#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

/// Диалог параметра сеанса: имя, синоним, комментарий и тип.  Строка у
/// параметра сеанса без предела, поэтому длина не запрашивается.
class SessionParameterDialog : public QDialog {
public:
    explicit SessionParameterDialog(const QStringList& catalogs, QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   int kind, int digits, int fraction, const QString& reference);
    void setEditMode(bool edit);

    QString name() const;
    QString synonym() const;
    QString comment() const;
    /// 0 — строка, 1 — число, 2 — дата, 3 — булево, 4 — ссылка.
    int kind() const;
    int digits() const;
    int fraction() const;
    QString reference() const;

private:
    void updateEnabled();

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* kind_ = nullptr;
    QSpinBox* digits_ = nullptr;
    QSpinBox* fraction_ = nullptr;
    QComboBox* reference_ = nullptr;
};
