#include "common_module_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

CommonModuleDialog::CommonModuleDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Свойства общего модуля"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);

    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    layout->addLayout(fields);

    auto* context = new QGroupBox(QStringLiteral("Контекст выполнения"), this);
    auto* contextLayout = new QVBoxLayout(context);
    global_ = new QCheckBox(QStringLiteral("Глобальный"), context);
    clientManaged_ = new QCheckBox(QStringLiteral("Клиент (управляемое приложение)"), context);
    clientOrdinary_ = new QCheckBox(QStringLiteral("Клиент (обычное приложение)"), context);
    server_ = new QCheckBox(QStringLiteral("Сервер"), context);
    external_ = new QCheckBox(QStringLiteral("Внешнее соединение"), context);
    serverCall_ = new QCheckBox(QStringLiteral("Вызов сервера"), context);
    privileged_ = new QCheckBox(QStringLiteral("Привилегированный"), context);
    contextLayout->addWidget(global_);
    contextLayout->addWidget(clientManaged_);
    contextLayout->addWidget(clientOrdinary_);
    contextLayout->addWidget(server_);
    contextLayout->addWidget(external_);
    contextLayout->addWidget(serverCall_);
    contextLayout->addWidget(privileged_);
    layout->addWidget(context);

    auto* reuseLayout = new QFormLayout();
    reuse_ = new QComboBox(this);
    reuse_->addItem(QStringLiteral("Не использовать"), 0);
    reuse_->addItem(QStringLiteral("В рамках вызова"), 1);
    reuse_->addItem(QStringLiteral("В рамках сеанса"), 2);
    reuseLayout->addRow(QStringLiteral("Повторное использование:"), reuse_);
    layout->addLayout(reuseLayout);

    auto* hint = v8::shell::label(
        QStringLiteral("Флаги влияют на компиляцию модуля; серверный код не должен "
                       "попадать в клиентский контекст."),
        v8::shell::LabelRole::Hint, this);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("contentHint"));
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void CommonModuleDialog::setValues(const QString& name, const QString& synonym,
                                   const QString& comment, bool global, bool clientManaged,
                                   bool server, bool external, bool clientOrdinary, bool serverCall,
                                   bool privileged, int returnValuesReuse) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    global_->setChecked(global);
    clientManaged_->setChecked(clientManaged);
    server_->setChecked(server);
    external_->setChecked(external);
    clientOrdinary_->setChecked(clientOrdinary);
    serverCall_->setChecked(serverCall);
    privileged_->setChecked(privileged);
    reuse_->setCurrentIndex(reuse_->findData(returnValuesReuse));
    if (reuse_->currentIndex() < 0) {
        reuse_->setCurrentIndex(0);
    }
}

void CommonModuleDialog::setEditMode(bool edit) {
    name_->setReadOnly(!edit);
}

QString CommonModuleDialog::name() const {
    return name_->text().trimmed();
}

QString CommonModuleDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString CommonModuleDialog::comment() const {
    return comment_->text();
}

bool CommonModuleDialog::global() const {
    return global_->isChecked();
}

bool CommonModuleDialog::clientManaged() const {
    return clientManaged_->isChecked();
}

bool CommonModuleDialog::server() const {
    return server_->isChecked();
}

bool CommonModuleDialog::external() const {
    return external_->isChecked();
}

bool CommonModuleDialog::clientOrdinary() const {
    return clientOrdinary_->isChecked();
}

bool CommonModuleDialog::serverCall() const {
    return serverCall_->isChecked();
}

bool CommonModuleDialog::privileged() const {
    return privileged_->isChecked();
}

int CommonModuleDialog::returnValuesReuse() const {
    return reuse_->currentData().toInt();
}
