#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Диалог новой надписи формы из базы: имя элемента, текст и контейнер, в
/// котором лежит выделенный элемент дерева (группа — внутрь неё, иначе
/// верхний уровень).  Запись надписи в payload снята с платформы 8.3.27
/// (ADR-0179).
class FormDecorationDialog final : public QDialog {
public:
    explicit FormDecorationDialog(QWidget* parent = nullptr);

    QString decorationName() const;
    QString decorationTitle() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* title_ = nullptr;
};
