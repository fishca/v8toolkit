#pragma once

#include <QHash>
#include <QScrollArea>
#include <QString>

#include "v8/formdesign/form_document.h"

/// Живой макет формы: настоящие контролы formui, расставленные по группам.
/// Клавиатурного редактирования здесь нет — холст только выбирает элементы и
/// принимает drag-and-drop из палитры.
class FormCanvas : public QScrollArea {
    Q_OBJECT

public:
    explicit FormCanvas(QWidget* parent = nullptr);

    void setDocument(const v8::formdesign::FormDocument& document);
    void setSelection(const QString& id);
    void refreshAppearance();

signals:
    void selected(const QString& id);
    void elementDropped(const QString& targetId, int type, int fieldKind, int buttonKind);

private:
    class Host;
    class Page;

    void rebuild();
    QWidget* buildElement(const v8::formdesign::Element& element);
    void makeInert(QWidget* widget);
    void clearHosts();

    const v8::formdesign::FormDocument* document_ = nullptr;
    Page* page_ = nullptr;
    QHash<QString, Host*> hosts_;
    QString selectedId_;
    int scrollPosition_ = 0;
};
