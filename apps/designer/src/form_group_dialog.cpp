#include "form_group_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormGroupDialog::FormGroupDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Новая группа"));
    setModal(true);
    resize(420, 180);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Группа добавляется в выбранную группу или страницу. "
                       "Ориентация задаёт расположение будущих дочерних элементов."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("ГруппаРеквизитов"));
    title_ = new QLineEdit(this);
    title_->setPlaceholderText(QStringLiteral("Реквизиты"));
    orientation_ = new QComboBox(this);
    orientation_->addItem(QStringLiteral("Вертикально"), false);
    orientation_->addItem(QStringLiteral("Горизонтально"), true);
    form->addRow(QStringLiteral("Имя"), name_);
    form->addRow(QStringLiteral("Заголовок"), title_);
    form->addRow(QStringLiteral("Ориентация"), orientation_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    name_->setFocus();
}

QString FormGroupDialog::groupName() const {
    return name_->text().trimmed();
}

QString FormGroupDialog::groupTitle() const {
    return title_->text().trimmed();
}

bool FormGroupDialog::horizontal() const {
    return orientation_->currentData().toBool();
}
