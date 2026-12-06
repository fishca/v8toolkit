#include "object_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QStringList>
#include <QVBoxLayout>

#include "v8/metadata/object_kinds.h"

namespace {

QString toQString(const std::u16string& text) {
    return QString::fromUtf16(text.data(), static_cast<qsizetype>(text.size()));
}

/// Подсказка поля ссылки: путь объекта метаданных пишется как в выгрузке XML,
/// допустимые виды берутся из реестра (ADR-0105).  У набора типов определяемого
/// типа допустимых видов много, поэтому подсказка показывает первые два
/// (ADR-0106).
QString referenceHint(const v8::metadata::ObjectPropertyInfo& property) {
    QStringList examples;
    for (const std::u16string& id : property.referenceKinds) {
        examples.append(toQString(id) + QStringLiteral(".Имя"));
    }
    if (examples.isEmpty()) {
        examples.append(QStringLiteral("Catalog.Имя"));
        if (property.kind == v8::metadata::ObjectPropertyKind::ReferenceList ||
            property.kind == v8::metadata::ObjectPropertyKind::TypeList) {
            examples.append(QStringLiteral("Document.Имя"));
        }
    }
    if (property.kind == v8::metadata::ObjectPropertyKind::TypeList && examples.size() > 2) {
        examples = examples.mid(0, 2);
    }
    return examples.join(QStringLiteral("; "));
}

/// Подпись поля свойства: обязательные свойства помечены звёздочкой.
QString propertyLabel(const v8::metadata::ObjectPropertyInfo& property) {
    QString label = toQString(property.title);
    if (property.required) {
        label += QStringLiteral(" *");
    }
    return label + QStringLiteral(":");
}

} // namespace

ObjectDialog::ObjectDialog(const QString& kindId, QWidget* parent) : QDialog(parent) {
    const v8::metadata::ObjectKindInfo* kind =
        v8::metadata::findObjectKind(kindId.toStdU16String());
    setWindowTitle(kind != nullptr ? toQString(kind->title) : QStringLiteral("Объект метаданных"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    fields_ = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    fields_->addRow(QStringLiteral("Имя:"), name_);
    fields_->addRow(QStringLiteral("Синоним:"), synonym_);
    fields_->addRow(QStringLiteral("Комментарий:"), comment_);
    // Свойства строятся по реестру вида: новый вид получает диалог без кода.
    for (const v8::metadata::ObjectPropertyInfo& property :
         v8::metadata::objectKindProperties(kindId.toStdU16String())) {
        PropertyField field;
        field.key = toQString(property.key);
        const bool reference = property.kind == v8::metadata::ObjectPropertyKind::Reference ||
                               property.kind == v8::metadata::ObjectPropertyKind::ReferenceList ||
                               property.kind == v8::metadata::ObjectPropertyKind::TypeList;
        if (property.values.empty()) {
            field.edit = new QLineEdit(this);
            if (reference) {
                // В описателе ссылка лежит UUID, в диалоге — путь объекта; пустой
                // список и незаполненная ссылка показываются пустым полем.
                const QString hint = referenceHint(property);
                field.edit->setPlaceholderText(hint);
                field.edit->setToolTip(hint);
            } else {
                field.edit->setText(toQString(property.defaultValue));
            }
            fields_->addRow(propertyLabel(property), field.edit);
        } else {
            field.combo = new QComboBox(this);
            const QString defaultNumber = toQString(property.defaultValue);
            int defaultIndex = -1;
            for (const v8::metadata::ObjectPropertyValue& value : property.values) {
                field.combo->addItem(toQString(value.title), toQString(value.name));
                field.values.append({toQString(value.name), toQString(value.number)});
                if (defaultIndex < 0 && field.values.back().second == defaultNumber) {
                    defaultIndex = field.combo->count() - 1;
                }
            }
            field.combo->setCurrentIndex(defaultIndex < 0 ? 0 : defaultIndex);
            fields_->addRow(propertyLabel(property), field.combo);
        }
        properties_.push_back(std::move(field));
    }
    layout->addLayout(fields_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void ObjectDialog::setValues(const ObjectForm& form) {
    name_->setText(form.name);
    synonym_->setText(form.synonym);
    comment_->setText(form.comment);
    for (PropertyField& field : properties_) {
        bool hasValue = false;
        QString selected;
        for (const QPair<QString, QString>& pair : form.properties) {
            if (pair.first.compare(field.key, Qt::CaseInsensitive) == 0) {
                selected = pair.second;
                hasValue = true;
                break;
            }
        }
        if (!hasValue) {
            continue;
        }
        if (field.combo != nullptr) {
            for (int index = 0; index < field.values.size(); ++index) {
                if (field.values.at(index).first.compare(selected, Qt::CaseInsensitive) == 0 ||
                    field.values.at(index).second == selected) {
                    field.combo->setCurrentIndex(index);
                    break;
                }
            }
        } else if (field.edit != nullptr) {
            field.edit->setText(selected);
        }
    }
}

ObjectForm ObjectDialog::form() const {
    ObjectForm result;
    result.name = name_->text().trimmed();
    result.synonym = synonym_->text().trimmed();
    result.comment = comment_->text();
    for (const PropertyField& field : properties_) {
        if (field.combo != nullptr) {
            result.properties.append({field.key, field.combo->currentData().toString()});
        } else if (field.edit != nullptr) {
            result.properties.append({field.key, field.edit->text().trimmed()});
        }
    }
    return result;
}
