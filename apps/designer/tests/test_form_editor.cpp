#include "test_framework.h"

#include "formdesign/element_tree.h"
#include "formdesign/form_design_common.h"
#include "formdesign/form_designer.h"
#include "formdesign/form_inspector.h"

#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMimeData>
#include <QTreeWidgetItemIterator>

#include <memory>

namespace {

using v8::form::FieldKind;
using v8::form::ItemType;
using v8::formdesign::ButtonKind;
using v8::formdesign::Element;
using v8::formdesign::FormDocument;

QString idOf(const Element& element) {
    return QString::fromStdString(element.id.toAsciiString());
}

ElementTree* treeOf(FormDesigner& designer) {
    return designer.findChild<ElementTree*>();
}

QTreeWidgetItem* treeItemById(ElementTree* tree, const QString& id) {
    if (tree == nullptr) {
        return nullptr;
    }
    QTreeWidgetItemIterator it(tree);
    while (*it != nullptr) {
        if ((*it)->data(0, Qt::UserRole).toString() == id) {
            return *it;
        }
        ++it;
    }
    return nullptr;
}

void sendKey(QWidget* widget, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent event(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(widget, &event);
}

/// Показывает конструктор, чтобы дерево получило геометрию для правки строки
/// и попадания мышью по элементу.
void showDesigner(FormDesigner& designer) {
    designer.resize(1100, 760);
    designer.show();
    QApplication::processEvents();
}

} // namespace

V8_TEST(form_editor_rename_element_validates_and_undoes) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    CHECK(designer->selectElementByName(QStringLiteral("Группа")));
    const QString groupId = idOf(designer->document().items[0]);

    CHECK(designer->renameElement(groupId, QStringLiteral("Основные")));
    CHECK_EQ(designer->document().items[0].name, std::u16string(u"Основные"));
    CHECK(designer->isDirty());

    CHECK(!designer->renameElement(groupId, QStringLiteral("Плохое имя")));
    CHECK_EQ(designer->document().items[0].name, std::u16string(u"Основные"));

    designer->undo();
    CHECK_EQ(designer->document().items[0].name, std::u16string(u"Группа"));
}

V8_TEST(form_editor_rename_duplicate_name_is_rejected) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    const QString firstId = idOf(designer->document().items[0]);
    designer->selectElement(QString());
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    const QString secondId = idOf(designer->document().items[1]);
    CHECK(firstId != secondId);

    CHECK(!designer->renameElement(secondId, QStringLiteral("Группа")));
    CHECK_EQ(designer->document().items[1].name, std::u16string(u"Группа2"));
}

V8_TEST(form_editor_delete_key_removes_selected) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    designer->addElement(static_cast<int>(ItemType::Field), 0, 0);
    CHECK_EQ(designer->document().items.size(), std::size_t{1});
    CHECK_EQ(designer->document().items[0].children.size(), std::size_t{1});

    ElementTree* tree = treeOf(*designer);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        return;
    }
    const QString fieldId = idOf(designer->document().items[0].children[0]);
    tree->setCurrentItem(treeItemById(tree, fieldId));
    sendKey(tree, Qt::Key_Delete);
    CHECK_EQ(designer->document().items[0].children.size(), std::size_t{0});

    designer->undo();
    CHECK_EQ(designer->document().items[0].children.size(), std::size_t{1});
}

V8_TEST(form_editor_f2_edits_name_in_place) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    showDesigner(*designer);
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    CHECK(designer->selectElementByName(QStringLiteral("Группа")));
    const QString groupId = idOf(designer->document().items[0]);

    ElementTree* tree = treeOf(*designer);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        return;
    }
    tree->setFocus();
    sendKey(tree, Qt::Key_F2);
    QLineEdit* editor = tree->findChild<QLineEdit*>(QStringLiteral("formElementRenameEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK_EQ(editor->text(), QStringLiteral("Группа"));
    editor->setText(QStringLiteral("Реквизиты"));
    sendKey(editor, Qt::Key_Return);
    QApplication::processEvents();
    QApplication::processEvents();

    CHECK_EQ(designer->document().items[0].name, std::u16string(u"Реквизиты"));
    CHECK_EQ(designer->document().items[0].id.toAsciiString(),
             groupId.toStdString());
}

V8_TEST(form_editor_search_filters_structure) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    designer->addElement(static_cast<int>(ItemType::Field), 0, 0);
    designer->selectElement(QString());
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    CHECK_EQ(designer->document().items.size(), std::size_t{2});

    ElementTree* tree = treeOf(*designer);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        return;
    }
    showDesigner(*designer);
    const QString firstGroup = idOf(designer->document().items[0]);
    const QString fieldId = idOf(designer->document().items[0].children[0]);
    const QString secondGroup = idOf(designer->document().items[1]);

    tree->setFilter(QStringLiteral("Поле"));
    CHECK(!treeItemById(tree, fieldId)->isHidden());
    CHECK(!treeItemById(tree, firstGroup)->isHidden());
    CHECK(treeItemById(tree, secondGroup)->isHidden());

    CHECK(tree->selectFirstMatch());
    CHECK_EQ(tree->selectedId(), fieldId);

    tree->setFilter(QString());
    CHECK(!treeItemById(tree, secondGroup)->isHidden());
}

V8_TEST(form_editor_copy_paste_inserts_new_subtree) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    designer->addElement(static_cast<int>(ItemType::Field), 0, 0);
    const QString fieldId = idOf(designer->document().items[0].children[0]);
    CHECK(designer->copySelected());

    designer->selectElement(QString());
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    CHECK_EQ(designer->document().items.size(), std::size_t{2});
    CHECK(designer->pasteSelected());
    CHECK_EQ(designer->document().items[1].children.size(), std::size_t{1});

    const Element& pasted = designer->document().items[1].children[0];
    CHECK(pasted.id.toAsciiString() != fieldId.toStdString());
    CHECK_EQ(pasted.name, std::u16string(u"Поле2"));
    std::u16string error;
    CHECK(designer->document().validate(&error));

    designer->undo();
    CHECK_EQ(designer->document().items[1].children.size(), std::size_t{0});
}

V8_TEST(form_editor_paste_detaches_unknown_attribute) {
    std::unique_ptr<FormDesigner> source(new FormDesigner(nullptr, false));
    source->formInspector()->attributeAdded();
    source->addElement(static_cast<int>(ItemType::Group), 0, 0);
    source->addElement(static_cast<int>(ItemType::Field), 0, 0);
    const QString fieldId = idOf(source->document().items[0].children[0]);
    source->formInspector()->elementPropertyChanged(
        fieldId, static_cast<int>(FormInspector::Property::DataPath),
        QStringLiteral("Реквизит"));
    CHECK_EQ(source->document().items[0].children[0].dataPath,
             std::u16string(u"Реквизит"));
    CHECK(source->copySelected());

    // В форме-приёмнике такого реквизита нет: поле вставляется, но без
    // несуществующей привязки, иначе документ не прошёл бы validate().
    std::unique_ptr<FormDesigner> target(new FormDesigner(nullptr, false));
    target->addElement(static_cast<int>(ItemType::Group), 0, 0);
    CHECK(target->pasteSelected());
    CHECK_EQ(target->document().items[0].children.size(), std::size_t{1});
    CHECK(target->document().items[0].children[0].dataPath.empty());
    std::u16string error;
    CHECK(target->document().validate(&error));
}

V8_TEST(form_editor_move_element_between_groups) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    designer->addElement(static_cast<int>(ItemType::Field), 0, 0);
    const QString groupA = idOf(designer->document().items[0]);
    const QString fieldId = idOf(designer->document().items[0].children[0]);
    designer->selectElement(QString());
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    const QString groupB = idOf(designer->document().items[1]);

    CHECK(designer->moveElement(fieldId, groupB, -1));
    CHECK_EQ(designer->document().items[0].children.size(), std::size_t{0});
    CHECK_EQ(designer->document().items[1].children.size(), std::size_t{1});

    // Элемент нельзя вложить в поле, а контейнер — внутрь себя.
    CHECK(!designer->moveElement(groupB, fieldId, -1));
    CHECK(!designer->moveElement(groupA, groupA, -1));

    CHECK(designer->moveElement(groupA, groupB, 1));
    CHECK_EQ(designer->document().items.size(), std::size_t{1});
    CHECK_EQ(designer->document().items[0].children.size(), std::size_t{2});
    // Теперь A — потомок B, и перенести B внутрь A нельзя.
    CHECK(!designer->moveElement(groupB, groupA, -1));
}

V8_TEST(form_editor_move_rejects_self_nesting) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    const QString outer = idOf(designer->document().items[0]);
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    const QString inner = idOf(designer->document().items[0].children[0]);

    CHECK(!designer->moveElement(outer, inner, -1));
    CHECK_EQ(designer->document().items.size(), std::size_t{1});
}

V8_TEST(form_editor_tree_drag_moves_to_group) {
    std::unique_ptr<FormDesigner> designer(new FormDesigner(nullptr, false));
    showDesigner(*designer);
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    designer->addElement(static_cast<int>(ItemType::Field), 0, 0);
    const QString fieldId = idOf(designer->document().items[0].children[0]);
    designer->selectElement(QString());
    designer->addElement(static_cast<int>(ItemType::Group), 0, 0);
    const QString groupB = idOf(designer->document().items[1]);

    ElementTree* tree = treeOf(*designer);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        return;
    }
    QApplication::processEvents();
    QTreeWidgetItem* target = treeItemById(tree, groupB);
    CHECK(target != nullptr);
    if (target == nullptr) {
        return;
    }
    const QRect rect = tree->visualItemRect(target);
    const QPoint position = rect.center();

    QMimeData mime;
    mime.setData(QLatin1String(v8::formdesign::ui::kElementIdMimeType),
                 fieldId.toUtf8());
    QDragEnterEvent enter(position, Qt::MoveAction, &mime, Qt::LeftButton,
                          Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &enter);
    CHECK(enter.isAccepted());

    QDropEvent drop(QPointF(position), Qt::MoveAction, &mime, Qt::LeftButton,
                    Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &drop);
    QApplication::processEvents();
    QApplication::processEvents();

    CHECK_EQ(designer->document().items[0].children.size(), std::size_t{0});
    CHECK_EQ(designer->document().items[1].children.size(), std::size_t{1});
}
