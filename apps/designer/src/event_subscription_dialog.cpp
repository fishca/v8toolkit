#include "event_subscription_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

EventSubscriptionDialog::EventSubscriptionDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Подписка на событие"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    sources_ = new QLineEdit(this);
    sources_->setPlaceholderText(
        QStringLiteral("Catalog.Справочник1, Document.Документ1 или CatalogObject"));
    event_ = new QComboBox(this);
    event_->setEditable(true);
    event_->setInsertPolicy(QComboBox::NoInsert);
    const struct {
        const char* name;
        const char* title;
    } events[] = {
        {"BeforeWrite", "Перед записью"},
        {"OnWrite", "При записи"},
        {"BeforeDelete", "Перед удалением"},
        {"Posting", "Обработка проведения"},
        {"UndoPosting", "Обработка удаления проведения"},
        {"Filling", "Обработка заполнения"},
        {"FillCheckProcessing", "Обработка проверки заполнения"},
        {"FormGetProcessing", "Обработка получения формы"},
        {"OnCopy", "При копировании"},
        {"OnSetNewNumber", "При установке нового номера"},
        {"OnSetNewCode", "При установке нового кода"},
        {"PresentationGetProcessing", "Обработка получения представления"},
        {"PresentationFieldsGetProcessing", "Обработка получения полей представления"},
        {"OnSendDataToMaster", "При отправке данных главному"},
        {"OnSendDataToSlave", "При отправке данных подчинённому"},
        {"OnSendNodeDataToSlave", "При отправке данных узла подчинённому"},
        {"OnReceiveDataFromMaster", "При получении данных от главного"},
        {"OnReceiveDataFromSlave", "При получении данных от подчинённого"},
    };
    for (const auto& event : events) {
        event_->addItem(QString::fromUtf8(event.title), QString::fromUtf8(event.name));
    }
    handler_ = new QLineEdit(this);
    handler_->setPlaceholderText(
        QStringLiteral("CommonModule.ОбщийМодуль1.Обработчик"));
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Источники:"), sources_);
    fields->addRow(QStringLiteral("Событие:"), event_);
    fields->addRow(QStringLiteral("Обработчик:"), handler_);
    layout->addLayout(fields);
    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Источники — объекты через запятую (Catalog.Имя, Document.Имя) "
                       "или наборы типов (CatalogObject, DocumentObject). Обработчик — "
                       "метод существующего общего модуля, например "
                       "CommonModule.ОбщийМодуль1.Обработчик."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void EventSubscriptionDialog::setValues(const QString& name, const QString& synonym,
                                        const QString& comment, const QStringList& sources,
                                        const QString& event, const QString& handler) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    sources_->setText(sources.join(QStringLiteral(", ")));
    if (!event.isEmpty()) {
        const int index = event_->findData(event);
        if (index >= 0) {
            event_->setCurrentIndex(index);
        } else {
            event_->setEditText(event);
        }
    }
    handler_->setText(handler);
}

QString EventSubscriptionDialog::name() const {
    return name_->text().trimmed();
}

QString EventSubscriptionDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString EventSubscriptionDialog::comment() const {
    return comment_->text();
}

QStringList EventSubscriptionDialog::sources() const {
    QStringList result;
    for (const QString& part : sources_->text().split(QStringLiteral(","), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            result << trimmed;
        }
    }
    return result;
}

QString EventSubscriptionDialog::event() const {
    const QString value = event_->currentData().toString();
    return value.isEmpty() ? event_->currentText().trimmed() : value;
}

QString EventSubscriptionDialog::handler() const {
    return handler_->text().trimmed();
}
