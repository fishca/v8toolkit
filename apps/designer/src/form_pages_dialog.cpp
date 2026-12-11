#include "form_pages_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormPagesDialog::FormPagesDialog(Mode mode, QWidget* parent) : QDialog(parent), mode_(mode) {
    const bool pages = mode_ == Mode::Pages;
    setWindowTitle(pages ? QStringLiteral("Новые страницы") : QStringLiteral("Новая страница"));
    setModal(true);
    resize(460, 190);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        pages ? QStringLiteral("Группа страниц пишется в форму из базы с закладками сверху. "
                               "Страницы добавляются пунктом «Добавить страницу…», когда "
                               "выбрана эта группа.")
              : QStringLiteral("Страница ложится в конец выбранной группы страниц; заголовок "
                               "виден на закладке. Заголовок можно не задавать — тогда на "
                               "закладке имя."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    name_ = new QLineEdit(this);
    name_->setPlaceholderText(pages ? QStringLiteral("Страницы") : QStringLiteral("Страница1"));
    title_ = new QLineEdit(this);
    title_->setPlaceholderText(QStringLiteral("Заголовок"));
    form->addRow(QStringLiteral("Имя"), name_);
    form->addRow(QStringLiteral("Заголовок"), title_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    // Подсказка заголовка повторяет имя: у страницы без заголовка платформа
    // всё равно показывает имя элемента.
    connect(name_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (title_->text().trimmed().isEmpty()) {
            title_->setPlaceholderText(text.trimmed().isEmpty() ? QStringLiteral("Заголовок")
                                                                : text.trimmed());
        }
    });
    name_->setFocus();
}

QString FormPagesDialog::itemName() const {
    return name_->text().trimmed();
}

QString FormPagesDialog::itemTitle() const {
    return title_->text().trimmed();
}
