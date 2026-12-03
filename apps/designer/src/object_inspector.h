#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>
#include <QHash>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

/// Одно свойство в инспекторе объектов.
struct ObjectInspectorProperty {
    enum class Kind {
        Text,
        Multiline,
        Boolean,
        Integer,
        Choice,
        ReadOnly,
    };

    QString key;
    QString label;
    QString category;
    QString description;
    Kind kind = Kind::Text;
    QString textValue;
    bool boolValue = false;
    int intValue = 0;
    /// Для Kind::Integer: -1 выводится как «Авто» и означает «не задано».
    bool automatic = false;
    QStringList choiceLabels;
    QVector<int> choiceValues;
    bool enabled = true;
};

/// Инспектор объектов в духе Delphi Object Inspector / панели Properties
/// Visual Studio: выбранный объект, вкладки «Свойства»/«События», категории,
/// двухколоночная таблица и редакторы по типу значения.
///
/// Виджет не знает о форме 1С.  Он только показывает переданные свойства и
/// сообщает об изменениях; применение к модели и запись в XML/.1CD делает
/// FormView.
class ObjectInspector : public QWidget {
    Q_OBJECT

public:
    explicit ObjectInspector(QWidget* parent = nullptr);

    void setObject(const QString& name, const QString& kind,
                   const QVector<ObjectInspectorProperty>& properties,
                   const QStringList& events = {});
    void clearObject();
    void setDirty(bool dirty);
    void setSaveText(const QString& text);
    void setStatus(const QString& text);
    void setSaveEnabled(bool enabled);

signals:
    void propertyChanged(const QString& key, const QVariant& value);
    void saveRequested();
    void revertRequested();
    void objectChanged(const QString& name);

private:
    void rebuild();
    QTreeWidget* createPropertyTree(QWidget* parent);
    QWidget* makeEditor(const ObjectInspectorProperty& property, QTreeWidget* parent);
    void applyFilter(const QString& text);

    QLabel* objectName_ = nullptr;
    QLabel* objectKind_ = nullptr;
    QLabel* status_ = nullptr;
    QLineEdit* filter_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QVector<QTreeWidget*> propertyTrees_;
    QTreeWidget* events_ = nullptr;
    QPushButton* saveButton_ = nullptr;
    QPushButton* revertButton_ = nullptr;
    QStringList eventNames_;
    QVector<ObjectInspectorProperty> propertiesData_;
    bool updating_ = false;
    bool dirty_ = false;
};
