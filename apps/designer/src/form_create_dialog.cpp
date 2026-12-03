#include "form_create_dialog.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

FormCreateDialog::FormCreateDialog(const QString& catalogName, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Создать форму"));
    setModal(true);
    resize(560, 230);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = new QLabel(
        QStringLiteral("Форма создаётся в платформенной выгрузке конфигурации "
                       "(«Конфигурация → Выгрузить конфигурацию в файлы»), "
                       "затем её можно загрузить в базу. Справочник: %1.")
            .arg(catalogName),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    dump_ = new QLineEdit(this);
    dump_->setPlaceholderText(QStringLiteral("Каталог с Configuration.xml и Catalogs/"));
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

    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("НоваяФорма"));
    form->addRow(QStringLiteral("Имя формы"), name_);

    synonym_ = new QLineEdit(this);
    synonym_->setPlaceholderText(QStringLiteral("Новая форма"));
    form->addRow(QStringLiteral("Синоним"), synonym_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (dumpPath().isEmpty() || formName().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Создать форму"),
                                 QStringLiteral("Укажите каталог выгрузки и имя формы."));
            return;
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    name_->setFocus();
}

QString FormCreateDialog::dumpPath() const {
    return dump_->text().trimmed();
}

QString FormCreateDialog::formName() const {
    return name_->text().trimmed();
}

QString FormCreateDialog::synonym() const {
    return synonym_->text().trimmed();
}
