#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

/// Диалог общего реквизита: имя, синоним, комментарий, тип и длина строки.
/// Состав (`Content`) пока не редактируется: объект создаётся без состава,
/// чтобы не писать неполный бинарный описатель.
class CommonAttributeDialog : public QDialog {
public:
    explicit CommonAttributeDialog(const QStringList& catalogs, QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   int kind, int length, int digits, int fraction, bool autoUse,
                   const QString& reference, const QStringList& content);
    void setEditMode(bool edit);

    QString name() const;
    QString synonym() const;
    QString comment() const;
    /// 0 — строка, 1 — число, 2 — дата, 3 — булево, 4 — ссылка.
    int kind() const;
    int length() const;
    int digits() const;
    int fraction() const;
    bool autoUse() const;
    QString reference() const;
    QStringList content() const;

private:
    void updateEnabled();

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* kind_ = nullptr;
    QSpinBox* length_ = nullptr;
    QSpinBox* digits_ = nullptr;
    QSpinBox* fraction_ = nullptr;
    QCheckBox* autoUse_ = nullptr;
    QComboBox* reference_ = nullptr;
    QLineEdit* content_ = nullptr;
};
