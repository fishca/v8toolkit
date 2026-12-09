#pragma once

#include <QHash>
#include <QPlainTextEdit>
#include <QSet>
#include <QVector>

#include "bsl_folding.h"

class QTimer;

/// Редактор модуля BSL с полосой номеров строк и сворачиванием блоков.
///
/// Слева направо в полосе: квадратики «+»/«−» у заголовков блоков, номера
/// строк и вертикальная линия, отделяющая поля от текста, — как в
/// Конфигураторе.  Свёрнутые строки скрываются через `QTextBlock::setVisible`;
/// сам документ при этом не меняется, поэтому undo/redo и сохранение работают
/// как обычно.
class BslEditor : public QPlainTextEdit {
public:
    explicit BslEditor(QWidget* parent = nullptr);

    /// Свернуть/развернуть блок, начинающийся на строке `line` (с нуля).
    void toggleFoldAtLine(int line);
    void expandAllFolds();
    /// Пересчитать блоки немедленно (без таймера) — для тестов и снимков.
    void refreshFolding();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    friend class BslFoldingGutter;

    void updateGutterWidth();
    void updateGutterArea(const QRect& rect, int dy);
    void paintGutter(QWidget* gutter, QPaintEvent* event);
    void mousePressInGutter(const QPoint& position);
    void scheduleFoldUpdate();
    void rebuildFolds();
    void applyFoldVisibility();
    int lineAtY(int y) const;
    int foldForCursorLine() const;

    QWidget* gutter_ = nullptr;
    QTimer* foldTimer_ = nullptr;
    QVector<v8::bsl::FoldRegion> regions_;
    QHash<int, v8::bsl::FoldRegion> byStart_;
    QHash<int, QString> keysByStart_;
    QSet<int> collapsedStarts_;
    QSet<QString> collapsedKeys_;
    int gutterWidth_ = 0;
    int lineNumberWidth_ = 0;
};
