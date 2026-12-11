#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Диалог группы страниц и страницы формы из базы.  Запись обоих элементов
/// снята с платформы 8.3.27: у группы вид 3 и закладки сверху, у страницы вид 4
/// (ADR-0180).
class FormPagesDialog final : public QDialog {
public:
    enum class Mode {
        /// Группа страниц: закладки, в которые кладутся страницы.
        Pages,
        /// Страница внутри выбранной группы страниц.
        Page,
    };

    explicit FormPagesDialog(Mode mode, QWidget* parent = nullptr);

    /// Имя элемента: группы страниц или страницы.
    QString itemName() const;
    /// Заголовок: у группы — над закладками, у страницы — на самой закладке.
    QString itemTitle() const;

private:
    Mode mode_ = Mode::Pages;
    QLineEdit* name_ = nullptr;
    QLineEdit* title_ = nullptr;
};
