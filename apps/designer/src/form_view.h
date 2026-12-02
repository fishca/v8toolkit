#pragma once

#include <QString>
#include <QWidget>

#include "v8/form/form.h"

class QLabel;
class QPlainTextEdit;
class QScrollArea;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

/// Просмотр управляемой формы из базы: дерево элементов, макет, реквизиты,
/// команды и модуль формы.  Отдельный виджет, чтобы окно не знало, как
/// устроена форма: MainWindow читает элемент `<guid>.0` и отдаёт разобранную
/// модель (ADR-0019).
class FormView : public QWidget {
public:
    explicit FormView(QWidget* parent = nullptr);

    /// Показывает разобранную форму.  `title` — имя вкладки/заголовок,
    /// `elementName` — элемент базы, из которого прочитаны данные.
    void setForm(const v8::form::Form& form, const QString& title, const QString& elementName);

    /// Открывает страницу формы по индексу — для снимков и проверки
    /// отрисовки конкретной вкладки без кликов мышью.
    void selectFormPage(int index);

    /// Пересобирает превью после смены светлой/тёмной темы: контролы формы
    /// читают палитру при создании.
    void refreshAppearance();

private:
    void fillTree();
    void fillPreview();
    void fillAttributes();
    void fillCommands();
    void fillModule();
    void addTreeItem(QTreeWidgetItem* parent, const v8::form::Item& item);
    void addItemsToLayout(QVBoxLayout* layout, const std::vector<v8::form::Item>& items);
    QWidget* buildItemWidget(const v8::form::Item& item);
    QWidget* buildGroupWidget(const v8::form::Item& item);
    QWidget* buildFieldWidget(const v8::form::Item& item);
    QWidget* buildButtonWidget(const v8::form::Item& item);
    QWidget* buildTableWidget(const v8::form::Item& item);
    QWidget* buildDecorationWidget(const v8::form::Item& item);

    v8::form::Form form_;
    QString title_;
    QString elementName_;
    QLabel* header_ = nullptr;
    QLabel* hint_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QScrollArea* previewArea_ = nullptr;
    QWidget* previewContent_ = nullptr;
    QVBoxLayout* previewLayout_ = nullptr;
    QTableWidget* attributes_ = nullptr;
    QTableWidget* commands_ = nullptr;
    QTabWidget* formPages_ = nullptr;
    QPlainTextEdit* module_ = nullptr;
};
