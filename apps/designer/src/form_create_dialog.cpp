#include "form_create_dialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormCreateDialog::FormCreateDialog(const QString& objectName, bool databaseMode, QWidget* parent)
    : QDialog(parent), databaseMode_(databaseMode) {
    setWindowTitle(databaseMode ? QStringLiteral("Создать форму в базе")
                                : QStringLiteral("Создать форму"));
    setModal(true);
    resize(560, 230);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        databaseMode
            ? QStringLiteral("Пустая управляемая форма создаётся прямо в базе, "
                             "без Конфигуратора и без выгрузки. Объект: %1.")
                  .arg(objectName)
            : QStringLiteral("Форма создаётся в платформенной выгрузке конфигурации "
                             "(«Конфигурация → Выгрузить конфигурацию в файлы»), "
                             "затем её можно загрузить в базу. Объект: %1.")
                  .arg(objectName),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    if (!databaseMode_) {
        dump_ = new QLineEdit(this);
        dump_->setPlaceholderText(
            QStringLiteral("Каталог с Configuration.xml и Catalogs/ (или Documents/)"));
        auto* dumpRow = new QWidget(this);
        auto* dumpLayout = new QHBoxLayout(dumpRow);
        dumpLayout->setContentsMargins(0, 0, 0, 0);
        dumpLayout->setSpacing(6);
        dumpLayout->addWidget(dump_, 1);
        auto* browse = new QPushButton(QStringLiteral("Обзор…"), dumpRow);
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Каталог выгрузки конфигурации"), dump_->text());
            if (!path.isEmpty()) {
                dump_->setText(path);
            }
        });
        dumpLayout->addWidget(browse);
        form->addRow(QStringLiteral("Выгрузка"), dumpRow);
    }

    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("НоваяФорма"));
    form->addRow(QStringLiteral("Имя формы"), name_);

    synonym_ = new QLineEdit(this);
    synonym_->setPlaceholderText(QStringLiteral("Новая форма"));
    form->addRow(QStringLiteral("Синоним"), synonym_);
    if (databaseMode_) {
        source_ = new QLineEdit(this);
        source_->setPlaceholderText(
            QStringLiteral("Необязательно: имя существующей формы для копирования"));
        form->addRow(QStringLiteral("Образец"), source_);
        apply_ = new QCheckBox(QStringLiteral("Применить сразу без Конфигуратора"), this);
        apply_->setChecked(true);
        form->addRow(QString(), apply_);
    }
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if ((!databaseMode_ && dumpPath().isEmpty()) || formName().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Создать форму"),
                                 databaseMode_
                                     ? QStringLiteral("Укажите имя формы.")
                                     : QStringLiteral("Укажите каталог выгрузки и имя формы."));
            return;
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    name_->setFocus();
}

QString FormCreateDialog::dumpPath() const {
    return dump_ != nullptr ? dump_->text().trimmed() : QString();
}

QString FormCreateDialog::formName() const {
    return name_->text().trimmed();
}

QString FormCreateDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString FormCreateDialog::sourceForm() const {
    return source_ != nullptr ? source_->text().trimmed() : QString();
}

bool FormCreateDialog::applyImmediately() const {
    return apply_ == nullptr || apply_->isChecked();
}
