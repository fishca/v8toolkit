#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

#include "v8/metadata/config_writer.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;

/// Диалог реквизита справочника: имя, тип и его параметры, синоним и
/// комментарий — то, что в 1С показывает палитра реквизита (ADR-0041).
class CatalogAttributeDialog final : public QDialog {
public:
    explicit CatalogAttributeDialog(QWidget* parent = nullptr);

    /// Заполняет поля для правки существующего реквизита.
    void setExisting(const QString& name, v8::metadata::AttributeKind kind, int length,
                     int digits, int fraction, const QString& synonym, const QString& comment,
                     const QString& referenceName = QString());

    /// Список справочников для типа «Ссылка».
    void setReferenceTargets(const QStringList& names);
    /// Режим внешнего объекта: без ссылок на объекты конфигурации и с
    /// подсказкой о записи прямо в файл (.epf/.erf, ADR-0235).
    void setExternalObjectMode(const QString& kindTitle);
    /// Реквизит табличной части внешнего объекта: тот же режим без ссылок,
    /// но заголовок и подсказка называют выбранную табличную часть.
    void setExternalTabularAttributeMode(const QString& kindTitle,
                                         const QString& tabularName);
    /// Реквизит управляемой формы внешнего объекта.  Комментария у записи
    /// реквизита формы нет, поэтому соответствующее поле не показывается.
    void setExternalFormAttributeMode(const QString& formName);
    /// Показывает исходный шаблон нераспознанного типа и выключает выбор и
    /// параметры типа: такой реквизит можно переименовать, но не переписать
    /// тип.  Для известного смешанного шаблона вызывается отдельное
    /// предупреждение setExternalFormTypeWarning().
    void setUnknownType(const QString& typeText, const QString& typePattern = QString());
    /// Добавляет к подсказке предупреждение о сохраняемых ветвях шаблона.
    void setExternalFormTypeWarning(const QString& warning);
    /// GUID типов ссылки внешнего реквизита: один или несколько через запятую,
    /// точку с запятой или пробел (у внешнего объекта нет конфигурации, из
    /// которой можно было бы вывести типы ссылки).
    void setExternalReferenceGuids(const QStringList& guids);
    /// GUID типов ссылки в нормализованном виде (нижний регистр, без скобок).
    /// Нераспознанные строки возвращаются как введены — для проверки.
    QStringList referenceGuids() const;
    /// Показывать ли флажок «Добавить поле ввода на форму»: при правке
    /// существующего реквизита формы поле уже есть и создавать его не нужно.
    void setAddFieldOptionVisible(bool visible);
    /// Создавать ли поле ввода на форме вместе с реквизитом.  Есть только в
    /// режиме реквизита формы; по умолчанию включено.
    bool addField() const;

    QString name() const;
    QString synonym() const;
    QString comment() const;
    v8::metadata::AttributeKind kind() const;
    QString referenceName() const;
    int length() const;
    int digits() const;
    int fraction() const;

private:
    void updateTypeFields();
    void accept() override;

    QLineEdit* name_ = nullptr;
    QComboBox* kind_ = nullptr;
    QFormLayout* form_ = nullptr;
    QLabel* hint_ = nullptr;
    QLabel* unknownType_ = nullptr;
    QComboBox* target_ = nullptr;
    QLineEdit* referenceGuids_ = nullptr;
    QSpinBox* length_ = nullptr;
    QSpinBox* digits_ = nullptr;
    QSpinBox* fraction_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QCheckBox* addField_ = nullptr;
    QPlainTextEdit* comment_ = nullptr;
    /// Диалог открыт для реквизита внешнего объекта: вместо списка объектов
    /// конфигурации тип «Ссылка» задаётся GUID-ами типов.
    bool externalMode_ = false;
    bool externalFormAttribute_ = false;
    bool typeLocked_ = false;
};
