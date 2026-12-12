#include "test_framework.h"

#include "object_inspector.h"

#include <QLineEdit>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <QString>

namespace {

QTreeWidget* eventsTree(ObjectInspector& inspector) {
    return inspector.findChild<QTreeWidget*>(QStringLiteral("objectInspectorEvents"));
}

QLineEdit* handlerEditor(QTreeWidget* tree, int row) {
    if (tree == nullptr) {
        return nullptr;
    }
    QTreeWidgetItem* item = tree->topLevelItem(row);
    if (item == nullptr) {
        return nullptr;
    }
    return qobject_cast<QLineEdit*>(tree->itemWidget(item, 1));
}

} // namespace

/// Вкладка «События» показывает обработчики из формы, а не «(не назначен)»:
/// панель свойств без этого не отличала привязанное событие от свободного
/// (ADR-0195).
V8_TEST(object_inspector_events_show_handlers) {
    ObjectInspector inspector;
    QVector<ObjectInspectorProperty> properties;
    ObjectInspectorProperty title;
    title.key = QStringLiteral("title");
    title.label = QStringLiteral("Заголовок");
    title.kind = ObjectInspectorProperty::Kind::Text;
    title.textValue = QStringLiteral("Статус");
    properties.push_back(title);

    QVector<ObjectInspectorEvent> events;
    events.push_back({QStringLiteral("OnChange"), QStringLiteral("СтатусПриИзменении"), true});
    events.push_back({QStringLiteral("StartChoice"), QString(), true});
    // Событие, у которого GUID не измерен: строка видна, но не правится.
    events.push_back({QStringLiteral("OnDrag"), QString(), false});
    inspector.setObject(QStringLiteral("ПолеСтатус"), QStringLiteral("Поле ввода"),
                        properties, events);

    QTreeWidget* tree = eventsTree(inspector);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        return;
    }
    CHECK_EQ(tree->topLevelItemCount(), 3);
    QTreeWidgetItem* first = tree->topLevelItem(0);
    CHECK_EQ(first->text(0).toStdString(), "OnChange");
    QLineEdit* bound = handlerEditor(tree, 0);
    CHECK(bound != nullptr);
    if (bound != nullptr) {
        CHECK_EQ(bound->text().toStdString(), "СтатусПриИзменении");
        CHECK(bound->isEnabled());
    }
    QTreeWidgetItem* second = tree->topLevelItem(1);
    CHECK_EQ(second->text(0).toStdString(), "StartChoice");
    QLineEdit* freeEvent = handlerEditor(tree, 1);
    CHECK(freeEvent != nullptr);
    if (freeEvent != nullptr) {
        CHECK(freeEvent->text().isEmpty());
        CHECK_EQ(freeEvent->placeholderText().toStdString(), "(не назначен)");
        CHECK(freeEvent->isEnabled());
    }
    QLineEdit* locked = handlerEditor(tree, 2);
    CHECK(locked != nullptr);
    if (locked != nullptr) {
        CHECK(!locked->isEnabled());
    }
}

/// Правка обработчика уходит сигналом ровно один раз и только при изменении
/// текста: набор того же имени не должен создавать заготовку процедуры повторно.
V8_TEST(object_inspector_events_edit_signal) {
    ObjectInspector inspector;
    QVector<ObjectInspectorEvent> events;
    events.push_back({QStringLiteral("OnChange"), QString(), true});
    inspector.setObject(QStringLiteral("ПолеСтатус"), QStringLiteral("Поле ввода"),
                        {}, events);

    QStringList names;
    QStringList handlers;
    QObject::connect(&inspector, &ObjectInspector::eventHandlerChanged,
                     [&names, &handlers](const QString& name, const QString& handler) {
                         names << name;
                         handlers << handler;
                     });

    QTreeWidget* tree = eventsTree(inspector);
    QLineEdit* editor = handlerEditor(tree, 0);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    editor->setText(QStringLiteral("СтатусПриИзменении"));
    QMetaObject::invokeMethod(editor, "editingFinished", Qt::DirectConnection);
    CHECK_EQ(names.size(), 1);
    if (names.size() == 1) {
        CHECK_EQ(names.at(0).toStdString(), "OnChange");
        CHECK_EQ(handlers.at(0).toStdString(), "СтатусПриИзменении");
    }
    // Повторный ввод того же значения — не правка.
    QMetaObject::invokeMethod(editor, "editingFinished", Qt::DirectConnection);
    CHECK_EQ(names.size(), 1);
    // Снятие обработчика — пустая строка.
    editor->setText(QString());
    QMetaObject::invokeMethod(editor, "editingFinished", Qt::DirectConnection);
    CHECK_EQ(names.size(), 2);
    if (names.size() == 2) {
        CHECK(handlers.at(1).isEmpty());
    }
}

/// У элемента без измеренных событий вкладка говорит об этом прямо.
V8_TEST(object_inspector_events_empty) {
    ObjectInspector inspector;
    inspector.setObject(QStringLiteral("Кнопка1"), QStringLiteral("Кнопка"), {}, {});
    QTreeWidget* tree = eventsTree(inspector);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        return;
    }
    CHECK_EQ(tree->topLevelItemCount(), 1);
    QTreeWidgetItem* row = tree->topLevelItem(0);
    CHECK(row != nullptr);
    if (row != nullptr) {
        CHECK_EQ(row->text(0).toStdString(), "Событий нет");
    }
}

/// Вкладка переживает смену объекта: выбор другого элемента и перечитывание
/// формы не выбрасывают со вкладки «События» на «Основные».
V8_TEST(object_inspector_keeps_tab_on_object_change) {
    ObjectInspector inspector;
    QVector<ObjectInspectorEvent> events;
    events.push_back({QStringLiteral("OnChange"), QString(), true});
    inspector.setObject(QStringLiteral("Поле1"), QStringLiteral("Поле ввода"), {}, events);

    auto* tabs = inspector.findChild<QTabWidget*>(QStringLiteral("objectInspectorTabs"));
    CHECK(tabs != nullptr);
    if (tabs == nullptr) {
        return;
    }
    int eventsTab = -1;
    for (int i = 0; i < tabs->count(); ++i) {
        if (tabs->tabText(i) == QStringLiteral("События")) {
            eventsTab = i;
            break;
        }
    }
    CHECK(eventsTab >= 0);
    if (eventsTab < 0) {
        return;
    }
    tabs->setCurrentIndex(eventsTab);
    // Второй объект с другим набором событий — панель пересобирается.
    events.clear();
    events.push_back({QStringLiteral("StartChoice"), QString(), true});
    inspector.setObject(QStringLiteral("Поле2"), QStringLiteral("Поле ввода"), {}, events);
    CHECK_EQ(tabs->tabText(tabs->currentIndex()).toStdString(), "События");
    QTreeWidget* tree = eventsTree(inspector);
    CHECK(tree != nullptr);
    if (tree != nullptr) {
        CHECK_EQ(tree->topLevelItemCount(), 1);
        if (tree->topLevelItemCount() == 1) {
            CHECK_EQ(tree->topLevelItem(0)->text(0).toStdString(), "StartChoice");
        }
    }
}
