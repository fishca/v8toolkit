#include "journal_column_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QVBoxLayout>

JournalColumnDialog::JournalColumnDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Графа журнала документов"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("Например, Организация"));
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    references_ = new QPlainTextEdit(this);
    references_->setPlaceholderText(
        QStringLiteral("Document.Документ1.Attribute.Организация\n"
                       "Document.Документ2.Attribute.Организация"));
    references_->setFixedHeight(96);
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Ссылки:"), references_);
    layout->addLayout(fields);
    auto* hint = new QLabel(
        QStringLiteral("Ссылки — реквизиты документов, зарегистрированных в журнале, по "
                       "одному в строке или через «;». Путь пишется как "
                       "Document.ИмяДокумента.Attribute.ИмяРеквизита. Все цели одной графы "
                       "обязаны иметь один и тот же тип: по нему строится поле таблицы "
                       "журнала."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, [this] { reject(); });
    layout->addWidget(buttons);
    resize(480, 320);
}

void JournalColumnDialog::setValues(const QString& name, const QString& synonym,
                                    const QString& comment, const QStringList& references) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    references_->setPlainText(references.join(QStringLiteral("\n")));
}

QString JournalColumnDialog::name() const {
    return name_->text().trimmed();
}

QString JournalColumnDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString JournalColumnDialog::comment() const {
    return comment_->text();
}

QStringList JournalColumnDialog::references() const {
    QStringList result;
    // Пути приходят и по одному в строке, и через «;» — принимаем оба вида,
    // пробелы вокруг пути обрезаем.
    for (const QString& line : references_->toPlainText().split(QLatin1Char('\n'))) {
        for (const QString& part : line.split(QLatin1Char(';'))) {
            const QString trimmed = part.trimmed();
            if (!trimmed.isEmpty()) {
                result << trimmed;
            }
        }
    }
    return result;
}

void JournalColumnDialog::accept() {
    if (name().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Имя графы"),
                             QStringLiteral("Имя не может быть пустым."));
        return;
    }
    if (references().isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Ссылки графы"),
            QStringLiteral("Укажите хотя бы один реквизит документа путём "
                           "Document.<имя>.Attribute.<имя>."));
        return;
    }
    QDialog::accept();
}
