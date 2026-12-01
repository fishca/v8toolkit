#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;
class QPlainTextEdit;

/// Диалог свойств справочника: страница «Основные» палитры 1С — имя, синоним,
/// комментарий, представления объекта и списка и пояснение (ADR-0038, ADR-0039).
///
/// Проверка имени (правила и занятость) выполняется писателем, чтобы диалог
/// не расходился с `v8tool 1cd update`: после неудачной проверки он просто
/// получает сообщение и остаётся открытым.
class CatalogEditDialog : public QDialog {
public:
    CatalogEditDialog(const QString& name, const QString& synonym, const QString& comment,
                      const QString& objectPresentation,
                      const QString& extendedObjectPresentation, const QString& listPresentation,
                      const QString& extendedListPresentation, const QString& explanation,
                      QWidget* parent = nullptr);

    QString name() const;
    QString synonym() const;
    QString comment() const;
    QString objectPresentation() const;
    QString extendedObjectPresentation() const;
    QString listPresentation() const;
    QString extendedListPresentation() const;
    QString explanation() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QPlainTextEdit* comment_ = nullptr;
    QLineEdit* objectPresentation_ = nullptr;
    QLineEdit* extendedObjectPresentation_ = nullptr;
    QLineEdit* listPresentation_ = nullptr;
    QLineEdit* extendedListPresentation_ = nullptr;
    QPlainTextEdit* explanation_ = nullptr;
};
