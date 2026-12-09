#include "bsl_editor.h"

#include "bsl_highlighter.h"

#include <QAction>
#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QResizeEvent>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextCursor>
#include <QTimer>
#include <QtMath>

namespace {

/// Сторона квадратика со знаком «+» (блок свёрнут) или «−» (развёрнут).
/// Размер подобран по шрифту редактора: маркер не должен быть крупнее строки.
int foldMarkerSize(const QFontMetrics& metrics) {
    return qBound(9, metrics.height() - 5, 13);
}

/// Ширина левой колонки под маркеры: квадратик и поля вокруг него.
int foldLaneWidth(const QFontMetrics& metrics) {
    return foldMarkerSize(metrics) + 8;
}

} // namespace

class BslFoldingGutter : public QWidget {
public:
    explicit BslFoldingGutter(BslEditor* editor) : QWidget(editor), editor_(editor) {
        setCursor(Qt::ArrowCursor);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        editor_->paintGutter(this, event);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            editor_->mousePressInGutter(event->pos());
        }
        QWidget::mousePressEvent(event);
    }

private:
    BslEditor* editor_ = nullptr;
};


BslEditor::BslEditor(QWidget* parent) : QPlainTextEdit(parent) {
    gutter_ = new BslFoldingGutter(this);
    gutter_->setObjectName(QStringLiteral("bslFoldingGutter"));
    (void)new BslHighlighter(document());

    connect(document(), &QTextDocument::contentsChanged, this,
            [this] { scheduleFoldUpdate(); });
    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this](int) { updateGutterWidth(); });
    connect(this, &QPlainTextEdit::updateRequest, this, &BslEditor::updateGutterArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            [this] { gutter_->update(); });

    foldTimer_ = new QTimer(this);
    foldTimer_->setSingleShot(true);
    foldTimer_->setInterval(60);
    connect(foldTimer_, &QTimer::timeout, this, &BslEditor::rebuildFolds);

    updateGutterWidth();
    // После setPlainText документ может ещё не иметь блоков; пересчёт
    // запускаем отложенно, чтобы не зависеть от порядка инициализации.
    scheduleFoldUpdate();
}

void BslEditor::updateGutterWidth() {
    const int digits = qMax(2, QString::number(qMax(1, blockCount())).size());
    const QFontMetrics metrics(font());
    lineNumberWidth_ = metrics.horizontalAdvance(QString(digits, QLatin1Char('9'))) + 14;
    gutterWidth_ = foldLaneWidth(metrics) + lineNumberWidth_;
    setViewportMargins(gutterWidth_, 0, 0, 0);
    if (gutter_ != nullptr) {
        const QRect rect = contentsRect();
        gutter_->setGeometry(rect.left(), rect.top(), gutterWidth_, rect.height());
        gutter_->update();
    }
}

void BslEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    if (gutter_ != nullptr) {
        const QRect rect = contentsRect();
        gutter_->setGeometry(rect.left(), rect.top(), gutterWidth_, rect.height());
    }
}

void BslEditor::updateGutterArea(const QRect& rect, int dy) {
    if (gutter_ == nullptr) {
        return;
    }
    if (dy != 0) {
        gutter_->scroll(0, dy);
    } else {
        gutter_->update(0, rect.y(), gutter_->width(), rect.height());
    }
}

void BslEditor::paintGutter(QWidget* gutter, QPaintEvent* event) {
    QPainter painter(gutter);
    painter.fillRect(event->rect(), palette().color(QPalette::Base));

    // Линия справа от номеров отделяет поля от текста модуля.  Рисуем её на
    // всю видимую высоту полосы: если следовать за строками, под последней
    // строкой линейка обрывалась бы.
    const int separatorX = gutter->width() - 1;
    QColor separatorColor = palette().color(QPalette::Text);
    separatorColor.setAlpha(55);
    painter.setPen(separatorColor);
    painter.drawLine(separatorX, event->rect().top(), separatorX, event->rect().bottom());

    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int viewportTop = event->rect().top();
    const int viewportBottom = event->rect().bottom();
    const QFontMetrics metrics(font());
    // Слева — колонка маркеров сворачивания, справа от неё — номера строк.
    const int foldLane = qMax(0, gutterWidth_ - lineNumberWidth_);
    const int markerSize = foldMarkerSize(metrics);
    const int markerCenterX = foldLane / 2;
    QColor numberColor = palette().color(QPalette::Text);
    numberColor.setAlpha(130);
    QColor frameColor = palette().color(QPalette::Text);
    frameColor.setAlpha(120);
    QColor glyphColor = palette().color(QPalette::Text);
    glyphColor.setAlpha(200);

    while (block.isValid() && top <= viewportBottom) {
        if (block.isVisible() && bottom >= viewportTop) {
            painter.setPen(numberColor);
            painter.drawText(QRect(foldLane, top, qMax(0, lineNumberWidth_ - 7),
                                   metrics.height()),
                             Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(block.blockNumber() + 1));

            const auto fold = byStart_.constFind(block.blockNumber());
            if (fold != byStart_.constEnd()) {
                const QRect marker(markerCenterX - markerSize / 2,
                                   top + (metrics.height() - markerSize) / 2, markerSize,
                                   markerSize);
                painter.setPen(QPen(frameColor, 1));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(marker.adjusted(0, 0, -1, -1));
                // Знак рисуем линиями: символ «+» из шрифта в квадратик
                // 9–13 px не помещается без размытия.
                const int arm = qMax(2, (markerSize * 3) / 10);
                const int centerX = marker.center().x();
                const int centerY = marker.center().y();
                painter.setPen(QPen(glyphColor, 1));
                painter.drawLine(centerX - arm, centerY, centerX + arm, centerY);
                if (collapsedStarts_.contains(block.blockNumber())) {
                    painter.drawLine(centerX, centerY - arm, centerX, centerY + arm);
                }
            }
        }
        block = block.next();
        if (!block.isValid()) {
            break;
        }
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
    }
}

int BslEditor::lineAtY(int y) const {
    const QTextCursor cursor = cursorForPosition(QPoint(1, y));
    return cursor.blockNumber();
}

void BslEditor::mousePressInGutter(const QPoint& position) {
    const int line = lineAtY(position.y());
    if (line < 0) {
        return;
    }
    // Сворачивание — только квадратик в левой колонке; номера строк не кнопки.
    if (position.x() >= qMax(0, gutterWidth_ - lineNumberWidth_)) {
        return;
    }
    toggleFoldAtLine(line);
}

void BslEditor::scheduleFoldUpdate() {
    if (foldTimer_ == nullptr) {
        return;
    }
    foldTimer_->start();
}

namespace {

QString foldKindKey(v8::bsl::FoldKind kind) {
    switch (kind) {
    case v8::bsl::FoldKind::Comment:
        return QStringLiteral("comment");
    case v8::bsl::FoldKind::Procedure:
        return QStringLiteral("procedure");
    case v8::bsl::FoldKind::Function:
        return QStringLiteral("function");
    case v8::bsl::FoldKind::Loop:
        return QStringLiteral("loop");
    case v8::bsl::FoldKind::Condition:
        return QStringLiteral("condition");
    case v8::bsl::FoldKind::Region:
        return QStringLiteral("region");
    }
    return QStringLiteral("block");
}

} // namespace

void BslEditor::refreshFolding() {
    if (foldTimer_ != nullptr) {
        foldTimer_->stop();
    }
    rebuildFolds();
}

void BslEditor::rebuildFolds() {
    regions_.clear();
    byStart_.clear();
    keysByStart_.clear();
    const QVector<v8::bsl::FoldRegion> found = v8::bsl::foldRegions(toPlainText());
    const int lastBlock = qMax(0, blockCount() - 1);
    QHash<QString, int> keyCounters;
    QSet<QString> liveKeys;
    for (const v8::bsl::FoldRegion& region : found) {
        // Ключ не зависит от номера строки: после вставки строк выше
        // свёрнутая область остаётся свёрнутой.
        const QString base = foldKindKey(region.kind) + QChar(0x1f) + region.title;
        const QString key = base + QChar(0x1f) + QString::number(keyCounters[base]++);
        liveKeys.insert(key);
        if (region.startLine < 0 || region.endLine <= region.startLine ||
            region.startLine > lastBlock) {
            continue;
        }
        v8::bsl::FoldRegion clamped = region;
        clamped.endLine = qMin(clamped.endLine, lastBlock);
        if (clamped.endLine <= clamped.startLine) {
            continue;
        }
        regions_.push_back(clamped);
        byStart_.insert(clamped.startLine, clamped);
        keysByStart_.insert(clamped.startLine, key);
    }

    // Восстанавливаем свёрнутые блоки по устойчивым ключам, а не только
    // по номерам строк: номера могли сдвинуться после вставки текста.
    collapsedStarts_.clear();
    for (auto it = keysByStart_.constBegin(); it != keysByStart_.constEnd(); ++it) {
        if (collapsedKeys_.contains(it.value())) {
            collapsedStarts_.insert(it.key());
        }
    }

    QSet<int> kept;
    for (int start : collapsedStarts_) {
        if (byStart_.contains(start)) {
            kept.insert(start);
        }
    }
    collapsedStarts_ = kept;
    collapsedKeys_.intersect(liveKeys);
    applyFoldVisibility();
    if (gutter_ != nullptr) {
        gutter_->update();
    }
}

void BslEditor::applyFoldVisibility() {
    QTextDocument* doc = document();
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        block.setVisible(true);
    }
    for (int start : collapsedStarts_) {
        const auto fold = byStart_.constFind(start);
        if (fold == byStart_.constEnd()) {
            continue;
        }
        for (int line = fold->startLine + 1; line <= fold->endLine; ++line) {
            QTextBlock block = doc->findBlockByNumber(line);
            if (block.isValid()) {
                block.setVisible(false);
            }
        }
    }
    // Курсор не должен остаться в скрытом тексте: иначе Ctrl+C/ввод
    // работают «в невидимом месте».  Переносим его на заголовок блока.
    QTextCursor cursor = textCursor();
    if (!cursor.block().isVisible()) {
        const int line = cursor.block().blockNumber();
        for (int start : collapsedStarts_) {
            const auto fold = byStart_.constFind(start);
            if (fold != byStart_.constEnd() && line > fold->startLine &&
                line <= fold->endLine) {
                cursor.movePosition(QTextCursor::Start);
                cursor.movePosition(QTextCursor::Down, QTextCursor::MoveAnchor,
                                    fold->startLine);
                setTextCursor(cursor);
                break;
            }
        }
    }
    viewport()->update();
}

void BslEditor::toggleFoldAtLine(int line) {
    const auto fold = byStart_.constFind(line);
    if (fold == byStart_.constEnd()) {
        return;
    }
    const auto key = keysByStart_.constFind(line);
    if (collapsedStarts_.contains(line)) {
        collapsedStarts_.remove(line);
        if (key != keysByStart_.constEnd()) {
            collapsedKeys_.remove(*key);
        }
    } else {
        collapsedStarts_.insert(line);
        if (key != keysByStart_.constEnd()) {
            collapsedKeys_.insert(*key);
        }
    }
    applyFoldVisibility();
    if (gutter_ != nullptr) {
        gutter_->update();
    }
}

void BslEditor::expandAllFolds() {
    if (collapsedStarts_.isEmpty() && collapsedKeys_.isEmpty()) {
        return;
    }
    collapsedStarts_.clear();
    collapsedKeys_.clear();
    applyFoldVisibility();
    if (gutter_ != nullptr) {
        gutter_->update();
    }
}

int BslEditor::foldForCursorLine() const {
    const int line = textCursor().blockNumber();
    if (byStart_.contains(line)) {
        return line;
    }
    for (const v8::bsl::FoldRegion& region : regions_) {
        if (line > region.startLine && line <= region.endLine) {
            return region.startLine;
        }
    }
    return -1;
}

void BslEditor::keyPressEvent(QKeyEvent* event) {
    const bool control = event->modifiers().testFlag(Qt::ControlModifier);
    const bool shift = event->modifiers().testFlag(Qt::ShiftModifier);
    if (control && shift && event->key() == Qt::Key_BracketLeft) {
        const int line = foldForCursorLine();
        if (line >= 0 && !collapsedStarts_.contains(line)) {
            toggleFoldAtLine(line);
        }
        return;
    }
    if (control && shift && event->key() == Qt::Key_BracketRight) {
        const int line = foldForCursorLine();
        if (line >= 0) {
            toggleFoldAtLine(line);
        }
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

void BslEditor::contextMenuEvent(QContextMenuEvent* event) {
    QMenu* menu = createStandardContextMenu();
    menu->addSeparator();
    const int line = foldForCursorLine();
    QAction* toggle = menu->addAction(
        line >= 0 && collapsedStarts_.contains(line) ? QStringLiteral("Развернуть блок")
                                                     : QStringLiteral("Свернуть блок"));
    toggle->setEnabled(line >= 0);
    connect(toggle, &QAction::triggered, this, [this, line] {
        if (line >= 0) {
            toggleFoldAtLine(line);
        }
    });
    QAction* expandAll = menu->addAction(QStringLiteral("Развернуть все блоки"));
    expandAll->setEnabled(!collapsedStarts_.isEmpty());
    connect(expandAll, &QAction::triggered, this, &BslEditor::expandAllFolds);
    menu->exec(event->globalPos());
    delete menu;
}
