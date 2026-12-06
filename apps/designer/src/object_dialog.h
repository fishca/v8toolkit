#pragma once

#include <QDialog>
#include <QString>
#include <QVector>
#include <utility>
#include <vector>

class QComboBox;
class QFormLayout;
class QLineEdit;
class QTableWidget;

/// Одно значение вида, у которого коллекция значений лежит в описателе
/// (значение перечисления, ADR-0112).  UUID пустой у нового значения.
struct ObjectFormValue {
    QString uuid;
    QString name;
    QString synonym;
    QString comment;
};

/// Поля диалога объекта метаданных общего движка: общие (имя, синоним,
/// комментарий) и свойства вида из реестра (ADR-0103).
struct ObjectForm {
    QString name;
    QString synonym;
    QString comment;
    /// Ключ свойства (`CATEGORY`) и выбранное значение — имя платформы
    /// (`ActionsPanel`) или число, если у свойства нет списка значений.
    QVector<QPair<QString, QString>> properties;
    /// Значения в порядке описателя (ADR-0112); пусто у видов без коллекции.
    QVector<ObjectFormValue> values;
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

    /// Добавляет строку значений и ставит курсор в её имя.
    void addValueRow(const ObjectFormValue& value);
    /// Переносит выбранную строку на `step` строк вверх (-1) или вниз (+1).
    void moveSelectedValue(int step);

    QFormLayout* fields_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    std::vector<PropertyField> properties_;
    /// Таблица значений; nullptr у вида без коллекции значений.
    QTableWidget* values_ = nullptr;
};
