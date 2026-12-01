#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;
class QPlainTextEdit;

/// Диалог свойств справочника: имя, синоним и комментарий (ADR-0038).
///
/// Проверка имени (правила и занятость) выполняется писателем, чтобы диалог
/// не расходился с `v8tool 1cd update`: после неудачной проверки он просто
/// получает сообщение и остаётся открытым.
class CatalogEditDialog : public QDialog {
public:
    CatalogEditDialog(const QString& name, const QString& synonym, const QString& comment,
                      QWidget* parent = nullptr);

    QString name() const;
    QString synonym() const;
    QString comment() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QPlainTextEdit* comment_ = nullptr;
};
