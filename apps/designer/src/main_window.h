#pragma once

#include <memory>

#include <QMainWindow>

#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/configuration.h"

class QPlainTextEdit;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

class MainWindow : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);

    /// Opens a configuration container or a file infobase.  Returns false and
    /// shows a message when the file cannot be read.
    bool openFile(const QString& path);

private:
    void buildMenu();
    void buildCentralWidget();
    void openDatabase();
    bool openPath(const QString& path);
    void populateTree();
    void populateCfTree();
    void loadCfSections(QTreeWidgetItem* item);
    void loadDemoModule();
    void runModule();
    void checkModule();
    void showProperties(int objectIndex, int attributeIndex = -1);
    void showCfProperties(QTreeWidgetItem* item);
    void appendOutput(const QString& text);

    v8::metadata::Configuration configuration_;
    std::unique_ptr<v8::metadata::cf::Reader> cfReader_;
    QString cfPath_;
    QTreeWidget* tree_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;
    QPlainTextEdit* output_ = nullptr;
    QTableWidget* properties_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QWidget* moduleTab_ = nullptr;
    QWidget* outputTab_ = nullptr;
};
