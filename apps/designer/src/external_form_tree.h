#pragma once

#include <functional>
#include <utility>

#include <QAction>
#include <QMenu>
#include <QString>

/// Label of a managed form in the external object tree.  The object's current
/// default form is the one named by `defaultFormUuid` in its metadata, not a
/// separate flag of the form record.
inline QString externalFormTreeLabel(const QString& displayName, bool isDefault) {
    if (!isDefault) {
        return displayName;
    }
    return displayName + QStringLiteral(" (основная)");
}

/// Adds the context-menu action which makes a form the default one.  The
/// action is disabled for the current default and triggers `onTriggered` only
/// when enabled, so callers keep the file-writing path in the connection.
inline QAction* addExternalFormDefaultAction(QMenu* menu, bool isDefault,
                                             std::function<void()> onTriggered) {
    QAction* action = menu->addAction(QStringLiteral("Назначить основной"));
    action->setEnabled(!isDefault);
    if (isDefault) {
        action->setToolTip(QStringLiteral("Форма уже основная"));
    }
    QObject::connect(action, &QAction::triggered, menu,
                     [onTriggered = std::move(onTriggered)] { onTriggered(); });
    return action;
}
