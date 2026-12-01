#pragma once

#include <QScrollArea>
#include <QString>
#include <QVariant>

#include "v8/formdesign/form_document.h"

class QVBoxLayout;

/// Инспектор свойств конструктора.  Показывает свойства выделенного элемента
/// или форму целиком; изменения отправляет сигналами, а применяет и складывает
/// в undo-стек FormDesigner.
class FormInspector : public QScrollArea {
    Q_OBJECT

public:
    enum class Property {
        Name,
        Title,
        Visible,
        ShowTitle,
        TitleLocation,
        Layout,
        Representation,
        Collapsible,
        FieldKind,
        DataPath,
        ButtonKind,
        ChoiceItems,
    };

    explicit FormInspector(QWidget* parent = nullptr);

    void setDocument(const v8::formdesign::FormDocument& document, const QString& selectedId);

signals:
    void formTitleChanged(const QString& title);
    void attributeAdded();
    void attributeRemoved(int index);
    void attributeChanged(int row, int column, const QString& value);
    void elementPropertyChanged(const QString& id, int property, const QVariant& value);
    void addColumnRequested(const QString& tableId);

private:
    void rebuild();
    void buildForm();
    void buildElement(const v8::formdesign::Element& element);
    void addSection(QVBoxLayout* layout, const QString& title);

    const v8::formdesign::FormDocument* document_ = nullptr;
    QString selectedId_;
    QWidget* content_ = nullptr;
    bool updating_ = false;
};
