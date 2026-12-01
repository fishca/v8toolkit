#include "form_inspector.h"

#include "form_design_common.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPair>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <optional>

namespace {

const char* fieldKindName(v8::form::FieldKind kind) {
    switch (kind) {
    case v8::form::FieldKind::Input:
        return "Поле ввода";
    case v8::form::FieldKind::CheckBox:
        return "Флажок";
    case v8::form::FieldKind::RadioButton:
        return "Переключатель";
    case v8::form::FieldKind::Calendar:
        return "Поле даты";
    case v8::form::FieldKind::Label:
        return "Надпись";
    default:
        return "Другое поле";
    }
}

void addElementField(QFormLayout* form, const QString& label, QWidget* editor) {
    auto* text = new QLabel(label);
    text->setObjectName(QStringLiteral("designerFieldLabel"));
    form->addRow(text, editor);
}

} // namespace

FormInspector::FormInspector(QWidget* parent) : QScrollArea(parent) {
    setObjectName(QStringLiteral("formInspector"));
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setMinimumWidth(270);
}

void FormInspector::setDocument(const v8::formdesign::FormDocument& document,
                                const QString& selectedId) {
    document_ = &document;
    selectedId_ = selectedId;
    rebuild();
}

void FormInspector::rebuild() {
    if (document_ == nullptr) {
        return;
    }
    if (content_ != nullptr) {
        takeWidget();
        content_->deleteLater();
        content_ = nullptr;
    }
    content_ = new QWidget;
    content_->setObjectName(QStringLiteral("formInspectorContent"));
    auto* layout = new QVBoxLayout(content_);
    layout->setContentsMargins(14, 12, 14, 16);
    layout->setSpacing(8);

    const v8::formdesign::Element* element = nullptr;
    if (!selectedId_.isEmpty()) {
        element = document_->find(v8::base::Guid::parse(selectedId_.toStdString()).value_or(
            v8::base::Guid{}));
    }
    if (element == nullptr) {
        selectedId_.clear();
        buildForm();
    } else {
        buildElement(*element);
    }

    layout->addStretch(1);
    setWidget(content_);
}

void FormInspector::addSection(QVBoxLayout* layout, const QString& title) {
    auto* heading = new QLabel(title);
    heading->setObjectName(QStringLiteral("designerSection"));
    layout->addWidget(heading);
    auto* line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setObjectName(QStringLiteral("designerSeparator"));
    layout->addWidget(line);
}

void FormInspector::buildForm() {
    auto* layout = qobject_cast<QVBoxLayout*>(content_->layout());
    if (layout == nullptr) {
        return;
    }
    addSection(layout, QStringLiteral("Форма"));

    auto* title = new QLineEdit(v8::formdesign::ui::toQString(document_->title));
    title->setObjectName(QStringLiteral("designerNameEdit"));
    connect(title, &QLineEdit::editingFinished, this, [this, title] {
        if (!updating_) {
            emit formTitleChanged(title->text());
        }
    });
    auto* titleLabel = new QLabel(QStringLiteral("Название"));
    titleLabel->setObjectName(QStringLiteral("designerFieldLabel"));
    layout->addWidget(titleLabel);
    layout->addWidget(title);

    auto* hint = new QLabel(QStringLiteral("Форма из групп и полей. Координат нет: "
                                           "положение задаёт группа, как в 1С."));
    hint->setObjectName(QStringLiteral("designerHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    addSection(layout, QStringLiteral("Реквизиты формы"));
    auto* attributes = new QTableWidget(0, 3, content_);
    attributes->setObjectName(QStringLiteral("designerAttributes"));
    attributes->setHorizontalHeaderLabels(
        {QStringLiteral("Имя"), QStringLiteral("Синоним"), QStringLiteral("Тип")});
    attributes->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    attributes->verticalHeader()->setVisible(false);
    attributes->setSelectionBehavior(QAbstractItemView::SelectRows);
    attributes->setSelectionMode(QAbstractItemView::SingleSelection);
    attributes->setAlternatingRowColors(true);
    attributes->setMinimumHeight(120);
    for (std::size_t i = 0; i < document_->attributes.size(); ++i) {
        const v8::formdesign::Attribute& attribute = document_->attributes[i];
        attributes->insertRow(static_cast<int>(i));
        attributes->setItem(static_cast<int>(i), 0,
                            new QTableWidgetItem(v8::formdesign::ui::toQString(attribute.name)));
        attributes->setItem(static_cast<int>(i), 1,
                            new QTableWidgetItem(v8::formdesign::ui::toQString(attribute.synonym)));
        attributes->setItem(static_cast<int>(i), 2,
                            new QTableWidgetItem(v8::formdesign::ui::toQString(attribute.typeHint)));
    }
    connect(attributes, &QTableWidget::itemChanged, this,
            [this](QTableWidgetItem* item) {
                if (!updating_ && item != nullptr) {
                    emit attributeChanged(item->row(), item->column(), item->text());
                }
            });
    layout->addWidget(attributes);

    auto* buttons = new QHBoxLayout;
    auto* add = new QPushButton(QStringLiteral("Добавить"));
    add->setObjectName(QStringLiteral("designerToolButton"));
    auto* remove = new QPushButton(QStringLiteral("Удалить"));
    remove->setObjectName(QStringLiteral("designerToolButton"));
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch(1);
    layout->addLayout(buttons);
    connect(add, &QPushButton::clicked, this, [this] { emit attributeAdded(); });
    connect(remove, &QPushButton::clicked, this, [this, attributes] {
        const int row = attributes->currentRow();
        if (row >= 0) {
            emit attributeRemoved(row);
        }
    });

    auto* note = new QLabel(QStringLiteral("Реквизит со значением «Тип» — строка-подсказка, "
                                           "как в просмотрщике формы."));
    note->setObjectName(QStringLiteral("designerHint"));
    note->setWordWrap(true);
    layout->addWidget(note);
}

void FormInspector::buildElement(const v8::formdesign::Element& element) {
    auto* layout = qobject_cast<QVBoxLayout*>(content_->layout());
    if (layout == nullptr) {
        return;
    }
    addSection(layout, v8::formdesign::ui::toQString(v8::formdesign::designerKindTitle(element)));

    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);

    auto* name = new QLineEdit(v8::formdesign::ui::toQString(element.name));
    name->setObjectName(QStringLiteral("designerNameEdit"));
    addElementField(form, QStringLiteral("Имя"), name);

    auto* title = new QLineEdit(v8::formdesign::ui::toQString(element.title));
    title->setObjectName(QStringLiteral("designerNameEdit"));
    addElementField(form, QStringLiteral("Заголовок"), title);

    auto* visible = new QCheckBox(QStringLiteral("Видимость"));
    visible->setChecked(element.visible);
    addElementField(form, QString(), visible);

    auto* showTitle = new QCheckBox(QStringLiteral("Показывать заголовок"));
    showTitle->setChecked(element.showTitle);
    if (element.type != v8::form::ItemType::Button) {
        addElementField(form, QString(), showTitle);
    } else {
        showTitle->hide();
    }

    if (element.type == v8::form::ItemType::Field ||
        element.type == v8::form::ItemType::Decoration) {
        auto* location = new QComboBox;
        const QList<QPair<QString, int>> locations = {
            {QStringLiteral("Авто"), static_cast<int>(v8::form::TitleLocation::Auto)},
            {QStringLiteral("Слева"), static_cast<int>(v8::form::TitleLocation::Left)},
            {QStringLiteral("Сверху"), static_cast<int>(v8::form::TitleLocation::Top)},
            {QStringLiteral("Справа"), static_cast<int>(v8::form::TitleLocation::Right)},
            {QStringLiteral("Снизу"), static_cast<int>(v8::form::TitleLocation::Bottom)},
            {QStringLiteral("Скрыт"), static_cast<int>(v8::form::TitleLocation::None)},
        };
        for (const auto& [text, value] : locations) {
            location->addItem(text, value);
        }
        location->setCurrentIndex(location->findData(static_cast<int>(element.titleLocation)));
        addElementField(form, QStringLiteral("Положение"), location);
        connect(location, &QComboBox::currentIndexChanged, this,
                [this, location](int) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::TitleLocation),
                            location->currentData());
                    }
                });
    }

    if (element.type == v8::form::ItemType::Group) {
        auto* groupLayout = new QComboBox;
        groupLayout->addItem(QStringLiteral("Вертикальная"),
                             static_cast<int>(v8::formdesign::GroupLayout::Vertical));
        groupLayout->addItem(QStringLiteral("Горизонтальная"),
                             static_cast<int>(v8::formdesign::GroupLayout::Horizontal));
        groupLayout->setCurrentIndex(groupLayout->findData(static_cast<int>(element.layout)));
        addElementField(form, QStringLiteral("Раскладка"), groupLayout);

        auto* representation = new QComboBox;
        representation->addItem(QStringLiteral("Без рамки"),
                                static_cast<int>(v8::form::GroupRepresentation::None));
        representation->addItem(QStringLiteral("Слабая"),
                                static_cast<int>(v8::form::GroupRepresentation::Weak));
        representation->addItem(QStringLiteral("Обычная"),
                                static_cast<int>(v8::form::GroupRepresentation::Normal));
        representation->addItem(QStringLiteral("Сильная"),
                                static_cast<int>(v8::form::GroupRepresentation::Strong));
        representation->setCurrentIndex(
            representation->findData(static_cast<int>(element.representation)));
        addElementField(form, QStringLiteral("Рамка"), representation);

        auto* collapsible = new QCheckBox(QStringLiteral("Свёртываемая"));
        collapsible->setChecked(element.collapsible);
        addElementField(form, QString(), collapsible);

        connect(groupLayout, &QComboBox::currentIndexChanged, this,
                [this, groupLayout](int) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::Layout),
                            groupLayout->currentData());
                    }
                });
        connect(representation, &QComboBox::currentIndexChanged, this,
                [this, representation](int) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::Representation),
                            representation->currentData());
                    }
                });
        connect(collapsible, &QCheckBox::toggled, this,
                [this](bool checked) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::Collapsible), checked);
                    }
                });
    }

    if (element.type == v8::form::ItemType::Field ||
        element.type == v8::form::ItemType::Column) {
        auto* fieldKind = new QComboBox;
        fieldKind->addItem(QStringLiteral("Поле ввода"),
                           static_cast<int>(v8::form::FieldKind::Input));
        fieldKind->addItem(QStringLiteral("Флажок"),
                           static_cast<int>(v8::form::FieldKind::CheckBox));
        fieldKind->addItem(QStringLiteral("Переключатель"),
                           static_cast<int>(v8::form::FieldKind::RadioButton));
        fieldKind->addItem(QStringLiteral("Поле даты"),
                           static_cast<int>(v8::form::FieldKind::Calendar));
        fieldKind->addItem(QStringLiteral("Надпись"),
                           static_cast<int>(v8::form::FieldKind::Label));
        fieldKind->setCurrentIndex(fieldKind->findData(static_cast<int>(element.fieldKind)));
        addElementField(form, QStringLiteral("Вид"), fieldKind);
        connect(fieldKind, &QComboBox::currentIndexChanged, this,
                [this, fieldKind](int) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::FieldKind),
                            fieldKind->currentData());
                    }
                });

        auto* dataCombo = new QComboBox;
        dataCombo->addItem(QStringLiteral("Без привязки"), QString());
        for (const v8::formdesign::Attribute& attribute : document_->attributes) {
            const QString attributeName = v8::formdesign::ui::toQString(attribute.name);
            dataCombo->addItem(attributeName, attributeName);
        }
        const QString dataPath = v8::formdesign::ui::toQString(element.dataPath);
        int dataIndex = dataCombo->findData(dataPath);
        if (dataIndex < 0) {
            dataCombo->addItem(dataPath, dataPath);
            dataIndex = dataCombo->count() - 1;
        }
        dataCombo->setCurrentIndex(dataIndex);
        addElementField(form, QStringLiteral("Данные"), dataCombo);
        connect(dataCombo, &QComboBox::currentIndexChanged, this,
                [this, dataCombo](int) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::DataPath),
                            dataCombo->currentData());
                    }
                });

        if (element.fieldKind == v8::form::FieldKind::RadioButton) {
            QStringList choices;
            for (const std::u16string& choice : element.choiceItems) {
                choices << v8::formdesign::ui::toQString(choice);
            }
            auto* choiceEdit = new QLineEdit(choices.join(QStringLiteral(", ")));
            choiceEdit->setPlaceholderText(QStringLiteral("Вариант 1, Вариант 2, …"));
            addElementField(form, QStringLiteral("Варианты"), choiceEdit);
            connect(choiceEdit, &QLineEdit::editingFinished, this,
                    [this, choiceEdit] {
                        if (!updating_) {
                            QStringList list;
                            for (const QString& part :
                                 choiceEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                                list << part.trimmed();
                            }
                            emit elementPropertyChanged(
                                selectedId_, static_cast<int>(Property::ChoiceItems), list);
                        }
                    });
        }
    }

    if (element.type == v8::form::ItemType::Button) {
        auto* buttonKind = new QComboBox;
        buttonKind->addItem(QStringLiteral("Обычная"),
                            static_cast<int>(v8::formdesign::ButtonKind::Normal));
        buttonKind->addItem(QStringLiteral("По умолчанию"),
                            static_cast<int>(v8::formdesign::ButtonKind::Primary));
        buttonKind->addItem(QStringLiteral("Команда"),
                            static_cast<int>(v8::formdesign::ButtonKind::Flat));
        buttonKind->setCurrentIndex(buttonKind->findData(static_cast<int>(element.buttonKind)));
        addElementField(form, QStringLiteral("Вид"), buttonKind);
        connect(buttonKind, &QComboBox::currentIndexChanged, this,
                [this, buttonKind](int) {
                    if (!updating_) {
                        emit elementPropertyChanged(
                            selectedId_, static_cast<int>(Property::ButtonKind),
                            buttonKind->currentData());
                    }
                });
    }

    if (element.type == v8::form::ItemType::Table) {
        auto* columns = new QLabel(QStringLiteral("Колонок: %1").arg(element.children.size()));
        columns->setObjectName(QStringLiteral("designerHint"));
        addElementField(form, QStringLiteral("Состав"), columns);
        auto* add = new QPushButton(QStringLiteral("Добавить колонку"));
        add->setObjectName(QStringLiteral("designerToolButton"));
        addElementField(form, QString(), add);
        connect(add, &QPushButton::clicked, this, [this] {
            emit addColumnRequested(selectedId_);
        });
    }

    layout->addLayout(form);

    connect(name, &QLineEdit::editingFinished, this, [this, name] {
        if (!updating_) {
            emit elementPropertyChanged(selectedId_, static_cast<int>(Property::Name),
                                        name->text());
        }
    });
    connect(title, &QLineEdit::editingFinished, this, [this, title] {
        if (!updating_) {
            emit elementPropertyChanged(selectedId_, static_cast<int>(Property::Title),
                                        title->text());
        }
    });
    connect(visible, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updating_) {
            emit elementPropertyChanged(selectedId_, static_cast<int>(Property::Visible),
                                        checked);
        }
    });
    connect(showTitle, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updating_) {
            emit elementPropertyChanged(selectedId_, static_cast<int>(Property::ShowTitle),
                                        checked);
        }
    });
}

