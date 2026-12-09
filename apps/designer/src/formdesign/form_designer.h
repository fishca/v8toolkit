#pragma once

#include <QString>
#include <QVariant>
#include <QWidget>

#include "v8/formdesign/form_document.h"

class ElementPalette;
class ElementTree;
class FormCanvas;
class FormInspector;
class QLineEdit;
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
    /// `externalPanels` — палитра, дерево структуры и инспектор свойств не
    /// входят в раскладку окна формы, а отдаются оболочке: MainWindow ставит
    /// их в док-панели (`structurePanel`, `formInspector`).  Тогда у холста
    /// формы в MDI-окне нет соседей, отнимающих ширину, а панели можно
    /// отстыковать в отдельное окно.  Без флага конструктор раскладывает их
    /// сам, как раньше: это путь для тестов и одиночного использования.
    explicit FormDesigner(QWidget* parent = nullptr, bool externalPanels = false);
    /// Гасит undo-стек до разрушения: при уничтожении QUndoStack сообщает
    /// `canUndoChanged`/`cleanChanged`, а `this` к этому моменту уже наполовину
    /// разрушен — в Debug это assert «class destructor may have already run».
    ~FormDesigner() override;

    /// Левая колонка конструктора (палитра «Элементы» + «Структура формы»).
    /// Она принадлежит конструктору, но раскладкой распоряжается MainWindow.
    QWidget* structurePanel() const {
        return structurePanel_;
    }
    /// Инспектор свойств конструктора: в оболочке живёт в правом доке.
    FormInspector* formInspector() const {
        return inspector_;
    }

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

    /// Правка из дерева структуры (F2, Del, контекстное меню, перетаскивание).
    /// Все команды идут через undo-стек, как и правка из палитры.
    bool renameElement(const QString& id, const QString& name);
    /// Переносит элемент в контейнер `newParentId` (пусто — корень формы) на
    /// позицию `index`; -1 — в конец контейнера.  Недопустимое вложение
    /// отклоняется с сообщением в статусной строке.
    bool moveElement(const QString& id, const QString& newParentId, int index);
    bool copySelected();
    bool cutSelected();
    /// Вставка из буфера обмена: в выбранный контейнер или после выбранного
    /// элемента.  Копия получает новые GUID и уникальные имена.
    bool pasteSelected();

    /// Поиск по структуре формы: Ctrl+F ставит курсор в поле, Esc/Ctrl+Shift+F
    /// снимают фильтр.
    void focusStructureSearch();
    void clearStructureFilter();
    /// Задаёт текст фильтра программно (снимки и smoke-прогоны).
    void setStructureFilter(const QString& text);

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
    bool validateElementName(const QString& name, const QString& exceptId,
                             QString* error) const;
    /// Удаляет элемент и ставит команду с указанным текстом в undo-стек.
    bool removeElement(const QString& id, const QString& text);
    bool pasteElements(const std::vector<v8::formdesign::Element>& elements);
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

    /// Колонка палитры и дерева; в док-режиме её забирает MainWindow.
    QWidget* structurePanel_ = nullptr;
    ElementPalette* palette_ = nullptr;
    ElementTree* tree_ = nullptr;
    QLineEdit* structureSearch_ = nullptr;
    FormCanvas* canvas_ = nullptr;
    FormInspector* inspector_ = nullptr;
    /// Панели отданы оболочке: в раскладке конструктора только холст.
    bool externalPanels_ = false;
    bool applying_ = false;
};
