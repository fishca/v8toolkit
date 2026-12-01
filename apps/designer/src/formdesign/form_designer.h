#pragma once

#include <QString>
#include <QVariant>
#include <QWidget>

#include "v8/formdesign/form_document.h"

class ElementPalette;
class ElementTree;
class FormCanvas;
class FormInspector;
class QUndoStack;
class DocumentCommand;

/// Вкладка конструктора управляемой формы.
///
/// Документ, undo-стек и выделение живут здесь; палитра, дерево, холст и
/// инспектор — только представления.  Все изменения проходят через снимок
/// документа, поэтому undo/redo не требуют отдельных команд на каждый вид
/// правки.
class FormDesigner : public QWidget {
    Q_OBJECT

public:
    explicit FormDesigner(QWidget* parent = nullptr);

    void newDocument();
    bool load(const QString& path, QString* error = nullptr);
    bool save(QString* error = nullptr);
    bool saveAs(const QString& path, QString* error = nullptr);

    QString filePath() const;
    QString displayTitle() const;
    bool isDirty() const;
    bool canUndo() const;
    bool canRedo() const;
    bool hasSelection() const {
        return !selectedId_.isEmpty();
    }
    const v8::formdesign::FormDocument& document() const {
        return document_;
    }

    void undo();
    void redo();
    void selectElement(const QString& id);
    bool selectElementByName(const QString& name);
    void addElement(int type, int fieldKind, int buttonKind);
    void deleteSelected();
    void duplicateSelected();
    void moveSelected(int delta);
    void refreshAppearance();

signals:
    void titleChanged();
    void dirtyChanged(bool dirty);
    void statusMessage(const QString& text);
    void canUndoChanged(bool canUndo);
    void canRedoChanged(bool canRedo);
    void selectionChanged(bool hasSelection);

private:
    friend class DocumentCommand;

    void buildUi();
    void applyDocument(const v8::formdesign::FormDocument& document);
    void commit(const v8::formdesign::FormDocument& before, const QString& text);
    void updateTitle();
    void handleAction(const QString& id, const QString& action);
    void addElementTo(const QString& parentId, int type, int fieldKind, int buttonKind);
    void applyProperty(const QString& id, int property, const QVariant& value);
    void addAttribute();
    void removeAttribute(int index);
    void changeAttribute(int row, int column, const QString& value);
    void changeFormTitle(const QString& title);

    v8::formdesign::Element* element(const QString& id);
    const v8::formdesign::Element* element(const QString& id) const;
    bool nameUsedByOther(const QString& name, const QString& exceptId) const;
    void setSelection(const QString& id);

    v8::formdesign::FormDocument document_;
    QUndoStack* undo_ = nullptr;
    QString filePath_;
    QString selectedId_;

    ElementPalette* palette_ = nullptr;
    ElementTree* tree_ = nullptr;
    FormCanvas* canvas_ = nullptr;
    FormInspector* inspector_ = nullptr;
    bool applying_ = false;
};
