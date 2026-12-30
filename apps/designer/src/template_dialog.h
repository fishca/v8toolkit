#pragma once

#include <optional>

#include <QDialog>
#include <QString>

#include "v8/metadata/external_object.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;

/// Поля диалога нового макета: имя, синоним, комментарий и тип платформы.
struct TemplateForm {
    QString name;
    QString synonym;
    QString comment;
    /// Имя типа платформы: `SpreadsheetDocument`, `TextDocument`, …
    QString type = QStringLiteral("SpreadsheetDocument");
    /// Внешний объект: создать макет без файла тела.  Допустимо для всех
    /// типов, кроме табличного документа.
    bool noBody = false;
};

/// Тип макета по имени платформы (`SpreadsheetDocument`, `TextDocument`, …),
/// как оно хранится в данных выпадающего списка диалога.  Понимает все семь
/// значений `ExternalTemplateKind`.
std::optional<v8::metadata::cf::ExternalTemplateKind> templateKindFromTypeName(const QString& type);

/// Диалог нового макета объекта (справочника, документа, отчёта, обработки)
/// или общего макета.  В обычном режиме предлагаются типы, которые движок
/// умеет писать телом: табличный документ, текстовый документ, двоичные данные
/// и схема компоновки.  Внешний объект получает все семь типов платформы и
/// флажок «Без тела» для типов, кроме табличного.
class TemplateDialog : public QDialog {
public:
    explicit TemplateDialog(QWidget* parent = nullptr);

    void setValues(const TemplateForm& form);
    TemplateForm form() const;
    /// Режим внешнего объекта: все типы `ExternalTemplateKind`, тело
    /// нетабличного макета берётся из выбранного файла или остаётся пустым
    /// (флажок «Без тела»); BinaryData оборачивает платформа.
    void setExternalObjectMode();

private:
    void updateNoBodyState();

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* type_ = nullptr;
    QCheckBox* noBody_ = nullptr;
    QLabel* hint_ = nullptr;
    bool externalMode_ = false;
};
