#pragma once

#include <QMainWindow>

#include "v8/metadata/configuration.h"

class QPlainTextEdit;
class QTabWidget;
class QTableWidget;
class QTreeWidget;

class MainWindow : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);

private:
    void buildMenu();
    void buildCentralWidget();
    void populateTree();
    void loadDemoModule();
    void runModule();
    void checkModule();
    void showProperties(int objectIndex, int attributeIndex = -1);
    void appendOutput(const QString& text);

    v8::metadata::Configuration configuration_;
    QTreeWidget* tree_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;
    QPlainTextEdit* output_ = nullptr;
    QTableWidget* properties_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QWidget* moduleTab_ = nullptr;
    QWidget* outputTab_ = nullptr;
};
