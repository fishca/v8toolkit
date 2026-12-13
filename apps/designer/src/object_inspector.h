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

/// Событие во вкладке «События»: имя события (`OnChange`, `OnCreateAtServer`)
/// и процедура-обработчик модуля формы.  Пустой обработчик — событие не
/// назначено; такие строки панель показывает по замеренной таблице событий
/// вида элемента (ADR-0195), чтобы видеть, какие события у него бывают.
struct ObjectInspectorEvent {
    QString name;
    QString handler;
    /// Ложь — событие только для чтения: у вида элемента событие не измерено,
    /// или источник формы не позволяет запись.
    bool editable = true;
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
                   const QVector<ObjectInspectorEvent>& events = {});
    void clearObject();
    void setDirty(bool dirty);
    void setSaveText(const QString& text);
    void setStatus(const QString& text);
    void setSaveEnabled(bool enabled);

signals:
    void propertyChanged(const QString& key, const QVariant& value);
    /// Правка обработчика события: пустая строка снимает обработчик.
    void eventHandlerChanged(const QString& name, const QString& handler);
    void saveRequested();
    void revertRequested();
    void objectChanged(const QString& name);


private:
    /// Пересобирает строки вкладок на месте.  Сами страницы создаются один раз
    /// в конструкторе: вкладка «События» → «Основные» не должна попасть на
    /// страницу, которую уже уничтожили вместе со стеком QTabWidget.
    void rebuild();
    /// Очищает строки всех страниц: объекта нет, показывать нечего.
    void clearRows();
    QTreeWidget* createPropertyTree(QWidget* parent);
    QTreeWidget* createEventsTree(QWidget* parent);
    QWidget* makeEditor(const ObjectInspectorProperty& property, QTreeWidget* parent);
    QWidget* makeEventHandlerEditor(const ObjectInspectorEvent& event, QTreeWidget* parent);
    void applyFilter(const QString& text);

    QLabel* objectName_ = nullptr;
    QLabel* objectKind_ = nullptr;
    QLabel* status_ = nullptr;
    QLineEdit* filter_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QVector<QTreeWidget*> propertyTrees_;
    /// У страницы есть свойства текущего объекта: вкладка видна и без фильтра.
    QVector<bool> pageHasProperties_;
    QTreeWidget* events_ = nullptr;
    QPushButton* saveButton_ = nullptr;
    QPushButton* revertButton_ = nullptr;
    QVector<ObjectInspectorEvent> eventsData_;
    QVector<ObjectInspectorProperty> propertiesData_;
    bool updating_ = false;
    bool dirty_ = false;
};
