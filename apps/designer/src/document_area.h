#pragma once

#include <QHash>
#include <QMdiArea>
#include <QString>
#include <QVector>

class QMdiSubWindow;

/// Рабочая область документов в стиле MDI: каждый модуль, форма или макет
/// открывается отдельным дочерним окном.  Класс повторяет ту часть API
/// QTabWidget, которую использует MainWindow (`currentWidget`, `addTab`,
/// `indexOf`, …), но вместо вкладок создаёт QMdiSubWindow.  Так окна можно
/// перекрывать, перемещать, максимизировать и располагать каскадом, как в
/// Конфигураторе 1С.
class DocumentArea : public QMdiArea {
    Q_OBJECT
public:
    explicit DocumentArea(QWidget* parent = nullptr);

    int addTab(QWidget* widget, const QString& title);
    void setTabText(int index, const QString& title);
    void setTabToolTip(int index, const QString& tooltip);
    int indexOf(QWidget* widget) const;
    void removeTab(int index);
    QWidget* currentWidget() const;
    void setCurrentWidget(QWidget* widget);
    int count() const;
    QWidget* widget(int index) const;

    /// Совместимость с прежним QTabWidget-кодом; в MDI не используется.
    void setDocumentMode(bool) {}

    QMdiSubWindow* subWindowFor(QWidget* widget) const;

    /// Перерисовывает полотно и заголовки подокон после смены гаммы или
    /// светлой/тёмной половины темы.
    void refreshAppearance();

signals:
    /// Активное дочернее окно сменилось; аргумент — прежний индекс вкладки
    /// (для совместимости с QTabWidget::currentChanged).
    void currentChanged(int index);
    /// Пользователь нажал закрытие у дочернего окна.  Получатель решает,
    /// закрывать ли документ (например, после вопроса о несохранённых правках).
    void tabCloseRequested(QWidget* widget);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void handleSubWindowActivated(QMdiSubWindow* window);

private:
    void removeWindow(QMdiSubWindow* window);
    int indexOfSubWindow(QMdiSubWindow* window) const;

    QVector<QWidget*> widgets_;
    QHash<QWidget*, QMdiSubWindow*> windows_;
    bool updatingCurrent_ = false;
};
