#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QLineEdit;
class QPlainTextEdit;

/// Диалог графы журнала документов: имя, синоним, комментарий и ссылки на
/// реквизиты зарегистрированных документов путями
/// `Document.<имя>.Attribute.<имя>` (ADR-0117).
class JournalColumnDialog : public QDialog {
public:
    explicit JournalColumnDialog(QWidget* parent = nullptr);

    /// Заполняет поля для правки существующей графы.
    void setValues(const QString& name, const QString& synonym, const QString& comment,
                   const QStringList& references);
    QString name() const;
    QString synonym() const;
    QString comment() const;
    QStringList references() const;

private:
    void accept() override;

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QPlainTextEdit* references_ = nullptr;
};
