#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QComboBox;
class QLineEdit;

/// Диалог подписки на событие: имя, синоним, комментарий, источники,
/// событие и обработчик.
class EventSubscriptionDialog : public QDialog {
public:
    explicit EventSubscriptionDialog(QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   const QStringList& sources, const QString& event,
                   const QString& handler);
    QString name() const;
    QString synonym() const;
    QString comment() const;
    QStringList sources() const;
    QString event() const;
    QString handler() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QLineEdit* sources_ = nullptr;
    QComboBox* event_ = nullptr;
    QLineEdit* handler_ = nullptr;
};
