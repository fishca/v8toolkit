#include "document_area.h"

#include <QEvent>
#include <QMdiSubWindow>
#include <QWidget>

DocumentArea::DocumentArea(QWidget* parent) : QMdiArea(parent) {
    setObjectName(QStringLiteral("documentArea"));
    setViewMode(QMdiArea::SubWindowView);
    setOption(QMdiArea::DontMaximizeSubWindowOnActivation, true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    connect(this, &QMdiArea::subWindowActivated, this, &DocumentArea::handleSubWindowActivated);
}

int DocumentArea::addTab(QWidget* widget, const QString& title) {
    if (widget == nullptr) {
        return -1;
    }
    if (const int existing = indexOf(widget); existing >= 0) {
        setTabText(existing, title);
        setCurrentWidget(widget);
        return existing;
    }

    auto* sub = new QMdiSubWindow(this);
    sub->setAttribute(Qt::WA_DeleteOnClose, false);
    sub->setWindowFlags(Qt::SubWindow | Qt::WindowTitleHint |
                        Qt::WindowSystemMenuHint | Qt::WindowMinMaxButtonsHint |
                        Qt::WindowCloseButtonHint);
    sub->setWidget(widget);
    sub->setWindowTitle(title);
    sub->setToolTip(title);
    sub->installEventFilter(this);
    sub->resize(qMax(480, viewport()->width() * 3 / 4),
                qMax(320, viewport()->height() * 3 / 4));
    addSubWindow(sub);
    widget->show();

    widgets_.append(widget);
    windows_.insert(widget, sub);
    const int index = widgets_.size() - 1;
    setCurrentWidget(widget);
    if (widgets_.size() > 1) {
        cascadeSubWindows();
    }
    return index;
}

void DocumentArea::setTabText(int index, const QString& title) {
    if (index < 0 || index >= widgets_.size()) {
        return;
    }
    if (QMdiSubWindow* sub = windows_.value(widgets_.at(index))) {
        sub->setWindowTitle(title);
    }
}

void DocumentArea::setTabToolTip(int index, const QString& tooltip) {
    if (index < 0 || index >= widgets_.size()) {
        return;
    }
    if (QMdiSubWindow* sub = windows_.value(widgets_.at(index))) {
        sub->setToolTip(tooltip);
    }
}

int DocumentArea::indexOf(QWidget* widget) const {
    return widget == nullptr ? -1 : static_cast<int>(widgets_.indexOf(widget));
}

void DocumentArea::removeTab(int index) {
    if (index < 0 || index >= widgets_.size()) {
        return;
    }
    QWidget* widget = widgets_.takeAt(index);
    QMdiSubWindow* sub = windows_.take(widget);
    if (sub != nullptr) {
        sub->removeEventFilter(this);
        // Не удаляем widget вместе с subwindow: вызывающий код (MainWindow)
        // сам решает, когда освободить документ.  Отвязываем его от MDI.
        widget->setParent(nullptr);
        sub->hide();
        removeSubWindow(sub);
        sub->deleteLater();
    }
    if (widgets_.isEmpty()) {
        emit currentChanged(-1);
    } else if (activeSubWindow() == nullptr) {
        setCurrentWidget(widgets_.first());
    }
}

QWidget* DocumentArea::currentWidget() const {
    if (QMdiSubWindow* sub = activeSubWindow()) {
        return sub->widget();
    }
    return nullptr;
}

void DocumentArea::setCurrentWidget(QWidget* widget) {
    if (widget == nullptr) {
        return;
    }
    QMdiSubWindow* sub = windows_.value(widget);
    if (sub == nullptr) {
        return;
    }
    if (sub->isMinimized()) {
        sub->setWindowState(sub->windowState() & ~Qt::WindowMinimized);
    }
    sub->show();
    sub->raise();
    setActiveSubWindow(sub);
}

int DocumentArea::count() const {
    return static_cast<int>(widgets_.size());
}

QWidget* DocumentArea::widget(int index) const {
    if (index < 0 || index >= widgets_.size()) {
        return nullptr;
    }
    return widgets_.at(index);
}

QMdiSubWindow* DocumentArea::subWindowFor(QWidget* widget) const {
    return windows_.value(widget);
}

bool DocumentArea::eventFilter(QObject* watched, QEvent* event) {
    auto* sub = qobject_cast<QMdiSubWindow*>(watched);
    if (sub != nullptr && event->type() == QEvent::Close) {
        if (QWidget* widget = sub->widget()) {
            // Закрытие обрабатывает MainWindow: для формы нужно спросить о
            // несохранённых правках, для модуля — просто убрать документ.
            emit tabCloseRequested(widget);
            return true;
        }
    }
    return QMdiArea::eventFilter(watched, event);
}

void DocumentArea::handleSubWindowActivated(QMdiSubWindow* window) {
    if (updatingCurrent_) {
        return;
    }
    const int index = indexOfSubWindow(window);
    emit currentChanged(index);
}

int DocumentArea::indexOfSubWindow(QMdiSubWindow* window) const {
    if (window == nullptr) {
        return -1;
    }
    for (auto it = windows_.cbegin(); it != windows_.cend(); ++it) {
        if (it.value() == window) {
            return indexOf(it.key());
        }
    }
    return -1;
}
