#pragma once

#include <memory>
#include <vector>

#include <QHash>
#include <QMainWindow>
#include <QString>

#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/configuration.h"

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPoint;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

class ObjectPalette;

class MainWindow : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);

    /// Opens a configuration container or a file infobase.  Returns false and
    /// shows a message when the file cannot be read.
    bool openFile(const QString& path);

    /// Selects the metadata object whose name matches `text` (exact name first,
    /// then the first name that contains it) and shows its palette, the way a
    /// click would.  Used by `--select` so screenshots and smoke runs can open a
    /// known object (ADR-0018).
    bool selectTreeNode(const QString& text);

private:
    /// Куда сообщать об ошибке открытия: диалог — для выбора файла мышью,
    /// панель «Сообщения» — для аргумента командной строки, где модальное окно
    /// недопустимо.
    enum class FailureReport { Dialog, Output };

    void buildMenu();
    void buildCentralWidget();
    void openDatabase();
    void openDatabaseFolder();
    bool openPath(const QString& path, FailureReport report);
    void populateTree();
    void populateCfTree();
    QTreeWidgetItem* addCfCategoryItem(QTreeWidgetItem* parent, int categoryIndex);
    QTreeWidgetItem* addCfPlaceholderItem(QTreeWidgetItem* parent, const QString& guid);
    QTreeWidgetItem* addCfObjectItem(QTreeWidgetItem* parent, int categoryIndex, int objectIndex);
    void loadCfSections(QTreeWidgetItem* item);
    void applyTreeFilter(const QString& text);
    bool filterTreeItem(QTreeWidgetItem* item, const QString& needle);
    void updateTreeHint();
    void loadDemoModule();
    void runModule();
    void checkModule();
    void showProperties(int objectIndex, int attributeIndex = -1);
    void showCfProperties(QTreeWidgetItem* item);
    /// Double click / Enter on a tree object: a common module opens its own
    /// source, as in the 1C configurator; every other object keeps showing
    /// properties.  A common module is a leaf — it has no composition.
    void activateCfObject(QTreeWidgetItem* item);
    void appendOutput(const QString& text);

    /// Right-click menu of the tree: the root node opens the four root
    /// modules and a metadata object opens its own modules, exactly as the 1C
    /// configurator does.
    void showTreeContextMenu(const QPoint& position);
    /// Opens a root module in its own read-only tab; does nothing when the
    /// configuration has no such module.
    void openRootModule(int moduleIndex);
    /// Opens one module of a metadata object («Модуль объекта», …) in its own
    /// read-only tab.
    void openObjectModule(int categoryIndex, int objectIndex, int moduleIndex);
    /// Creates (or activates) the read-only tab of a module; `elementName`
    /// identifies it, so the same module never opens twice.
    void openModuleTab(const QString& title, const QString& elementName, const QString& text,
                       bool present);
    /// Closes the tabs opened for a previously opened base.
    void closeModuleTabs();
    /// Root modules of the open base, read once and cached.
    const std::vector<v8::metadata::cf::RootModule>& rootModules();
    /// Editor of the current tab when it is a root module tab, otherwise the
    /// editor of the bundled BSL example.  After a run the «Сообщения» tab is
    /// active, so the last module tab stays the source of the next run.
    QPlainTextEdit* currentModuleEditor() const;

    v8::metadata::Configuration configuration_;
    std::unique_ptr<v8::metadata::cf::Reader> cfReader_;
    QString cfPath_;
    QTreeWidget* tree_ = nullptr;
    QLineEdit* treeFilter_ = nullptr;
    QLabel* treeHint_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;
    QPlainTextEdit* output_ = nullptr;
    /// Вкладка «Свойства»: палитра объекта для узла метаданных и плоская
    /// таблица для остальных узлов дерева (корень, коллекции, состав).
    QStackedWidget* propertiesStack_ = nullptr;
    QTableWidget* properties_ = nullptr;
    ObjectPalette* objectPalette_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QWidget* moduleTab_ = nullptr;
    QWidget* outputTab_ = nullptr;
    std::vector<v8::metadata::cf::RootModule> rootModules_;
    bool rootModulesLoaded_ = false;
    /// Module element (`<guid>.0`, …) → tab, so that opening the same module
    /// twice selects the tab instead of creating a duplicate.
    QHash<QString, QWidget*> moduleTabs_;
    QHash<QWidget*, QPlainTextEdit*> moduleTabEditors_;
    /// Last selected module tab: keeps «Выполнить» on the module the user
    /// opened even after the result switched the view to «Сообщения».
    QWidget* lastModuleTab_ = nullptr;
};
