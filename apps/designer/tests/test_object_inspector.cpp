#include "test_framework.h"

#include "object_inspector.h"

#include <QCoreApplication>
#include <QLineEdit>
#include <QStackedWidget>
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

namespace {

QTabWidget* tabsOf(ObjectInspector& inspector) {
    return inspector.findChild<QTabWidget*>(QStringLiteral("objectInspectorTabs"));
}

QTreeWidget* eventsOf(ObjectInspector& inspector) {
    return inspector.findChild<QTreeWidget*>(QStringLiteral("objectInspectorEvents"));
}

QVector<QWidget*> pagesOf(ObjectInspector& inspector) {
    QVector<QWidget*> pages;
    QTabWidget* tabs = tabsOf(inspector);
    if (tabs == nullptr) {
        return pages;
    }
    for (int i = 0; i < tabs->count(); ++i) {
        pages.push_back(tabs->widget(i));
    }
    return pages;
}

ObjectInspectorProperty textProperty(const QString& key, const QString& category) {
    ObjectInspectorProperty property;
    property.key = key;
    property.label = QStringLiteral("Заголовок ") + key;
    property.category = category;
    property.kind = ObjectInspectorProperty::Kind::Text;
    property.textValue = QStringLiteral("значение");
    return property;
}

} // namespace

/// Страницы вкладок не пересоздаются: удалённая страница, оставшаяся текущей
/// страницей стека QTabWidget, роняет приложение при переключении
/// «События» → «Основные» (найдено по дампам падения).
V8_TEST(object_inspector_reuses_tab_pages) {
    ObjectInspector inspector;
    const QVector<ObjectInspectorProperty> properties = {
        textProperty(QStringLiteral("name"), QStringLiteral("Данные")),
        textProperty(QStringLiteral("hint"), QStringLiteral("Поведение")),
    };
    QVector<ObjectInspectorEvent> events = {
        {QStringLiteral("OnChange"), QString(), true},
    };
    inspector.setObject(QStringLiteral("Поле1"), QStringLiteral("Поле ввода"), properties,
                        events);
    const QVector<QWidget*> first = pagesOf(inspector);
    CHECK(!first.isEmpty());

    QVector<ObjectInspectorEvent> otherEvents = {
        {QStringLiteral("StartChoice"), QStringLiteral("ПриВыборе"), true},
    };
    inspector.setObject(QStringLiteral("Поле2"), QStringLiteral("Поле ввода"), properties,
                        otherEvents);
    const QVector<QWidget*> second = pagesOf(inspector);
    CHECK_EQ(first.size(), second.size());
    if (first.size() == second.size()) {
        for (int i = 0; i < first.size(); ++i) {
            CHECK(first.at(i) == second.at(i));
        }
    }

    inspector.clearObject();
    const QVector<QWidget*> third = pagesOf(inspector);
    CHECK_EQ(first.size(), third.size());
    if (first.size() == third.size()) {
        for (int i = 0; i < first.size(); ++i) {
            CHECK(first.at(i) == third.at(i));
        }
    }
    // Стек QTabWidget по-прежнему состоит из этих же страниц.
    auto* stack =
        inspector.findChild<QStackedWidget*>(QStringLiteral("qt_tabwidget_stackedwidget"));
    CHECK(stack != nullptr);
    if (stack != nullptr) {
        CHECK_EQ(stack->count(), third.size());
        for (int i = 0; i < stack->count(); ++i) {
            CHECK_EQ(stack->widget(i), third.at(i));
        }
    }
}

/// Пересборка инспектора и переключение вкладок не оставляют в стеке
/// QTabWidget страницы, которых в нём уже нет: именно такое расхождение и
/// роняло приложение при переходе с «Событий» на «Основные».
V8_TEST(object_inspector_rebuild_keeps_stack_consistent) {
    ObjectInspector inspector;
    QTabWidget* tabs = tabsOf(inspector);
    CHECK(tabs != nullptr);
    if (tabs == nullptr) {
        return;
    }
    auto* stack =
        inspector.findChild<QStackedWidget*>(QStringLiteral("qt_tabwidget_stackedwidget"));
    CHECK(stack != nullptr);
    if (stack == nullptr) {
        return;
    }
    QLineEdit* filter = inspector.findChild<QLineEdit*>(QStringLiteral("objectInspectorFilter"));
    CHECK(filter != nullptr);
    const QVector<QWidget*> pages = pagesOf(inspector);
    CHECK(!pages.isEmpty());

    const QStringList categories = {QStringLiteral("Данные"), QStringLiteral("Поведение"),
                                    QStringLiteral("Раскладка"), QStringLiteral("Оформление"),
                                    QStringLiteral("Прочее"), QString()};
    unsigned int seed = 7;
    const auto next = [&seed](int bound) {
        seed = seed * 1103515245u + 12345u;
        return bound > 0 ? static_cast<int>((seed >> 16) % static_cast<unsigned int>(bound)) : 0;
    };
    for (int iteration = 0; iteration < 250; ++iteration) {
        if (iteration % 17 == 16) {
            inspector.clearObject();
        } else {
            QVector<ObjectInspectorProperty> properties;
            const int count = next(7);
            for (int i = 0; i < count; ++i) {
                properties.push_back(
                    textProperty(QStringLiteral("field%1").arg(i), categories.at(next(6))));
            }
            QVector<ObjectInspectorEvent> events;
            const int eventCount = next(5);
            for (int i = 0; i < eventCount; ++i) {
                events.push_back({QStringLiteral("Event%1").arg(i), QString(), next(2) == 0});
            }
            inspector.setObject(QStringLiteral("Элемент%1").arg(iteration),
                                QStringLiteral("Поле ввода"), properties, events);
            QTreeWidget* eventsTree = eventsOf(inspector);
            CHECK(eventsTree != nullptr);
        }
        if (filter != nullptr) {
            filter->setText(next(3) == 0 ? QStringLiteral("Заголовок field1") : QString());
        }
        if (tabs->count() > 0) {
            tabs->setCurrentIndex(next(tabs->count()));
        }
        QCoreApplication::processEvents();

        CHECK_EQ(stack->count(), tabs->count());
        for (int i = 0; i < tabs->count(); ++i) {
            CHECK(tabs->widget(i) == pages.at(i));
        }
        if (tabs->count() > 0) {
            CHECK_EQ(stack->currentWidget(), tabs->currentWidget());
        }
    }
}
