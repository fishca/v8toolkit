#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;
class QPlainTextEdit;

/// Свойства внешней обработки/отчёта: имя, синоним и комментарий — то, что
/// 1С показывает на странице «Основные» у корневого объекта файла .epf/.erf.
/// Остальные свойства объекта (реквизиты, формы, макеты) правятся отдельно.
class ExternalObjectDialog final : public QDialog {
public:
    /// `creating` заменяет подписи на «Создать» и подсказку о новом файле.
    ExternalObjectDialog(const QString& kindTitle, const QString& name, const QString& synonym,
                         const QString& comment, QWidget* parent = nullptr,
                         bool creating = false);

    QString name() const;
    QString synonym() const;
    QString comment() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QPlainTextEdit* comment_ = nullptr;
};
