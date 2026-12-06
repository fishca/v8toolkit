#pragma once

#include <QDialog>
#include <QString>
#include <QVector>
#include <utility>
#include <vector>

class QComboBox;
class QFormLayout;
class QLineEdit;

/// Поля диалога объекта метаданных общего движка: общие (имя, синоним,
/// комментарий) и свойства вида из реестра (ADR-0103).
struct ObjectForm {
    QString name;
    QString synonym;
    QString comment;
    /// Ключ свойства (`CATEGORY`) и выбранное значение — имя платформы
    /// (`ActionsPanel`) или число, если у свойства нет списка значений.
    QVector<QPair<QString, QString>> properties;
};

/// Диалог создания и правки объекта любого вида, который умеет общий движок.
/// Поля строятся по `ObjectKindInfo` и `ObjectPropertyInfo`, поэтому новый вид
/// не требует отдельного диалога.
class ObjectDialog : public QDialog {
public:
    explicit ObjectDialog(const QString& kindId, QWidget* parent = nullptr);

    /// Заполняет поля; значения свойств принимаются именами платформы или
    /// числами, неизвестное значение оставляет текущий выбор.
    void setValues(const ObjectForm& form);
    ObjectForm form() const;

private:
    struct PropertyField {
        QString key;
        QComboBox* combo = nullptr;
        QLineEdit* edit = nullptr;
        /// Пары «имя платформы — число» в порядке списка вида.
        QVector<QPair<QString, QString>> values;
    };

    QFormLayout* fields_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    std::vector<PropertyField> properties_;
};
