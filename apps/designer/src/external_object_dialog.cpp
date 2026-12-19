#include "external_object_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

ExternalObjectDialog::ExternalObjectDialog(const QString& kindTitle, const QString& name,
                                           const QString& synonym, const QString& comment,
                                           QWidget* parent, bool creating)
    : QDialog(parent) {
    setWindowTitle(creating ? QStringLiteral("Создание: %1").arg(kindTitle)
                            : QStringLiteral("Свойства: %1").arg(kindTitle));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout();

    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QPlainTextEdit(this);
    comment_->setFixedHeight(64);
    form->addRow(QStringLiteral("Имя:"), name_);
    form->addRow(QStringLiteral("Синоним:"), synonym_);
    form->addRow(QStringLiteral("Комментарий:"), comment_);
    layout->addLayout(form);

    auto* hint =
        new QLabel(creating
                       ? QStringLiteral("Свойства будут записаны прямо в новый файл внешнего объекта.")
                       : QStringLiteral("Свойства записываются прямо в файл внешнего объекта."),
                   this);
    hint->setObjectName(QStringLiteral("contentHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)
        ->setText(creating ? QStringLiteral("Создать") : QStringLiteral("Записать"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, [this] { reject(); });
    layout->addWidget(buttons);

    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setPlainText(comment);
    resize(460, 260);
}

QString ExternalObjectDialog::name() const {
    return name_->text().trimmed();
}

QString ExternalObjectDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString ExternalObjectDialog::comment() const {
    return comment_->toPlainText();
}
