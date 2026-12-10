#include "mxl_view.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <QAbstractScrollArea>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "mxledit/mxl_layout.h"
#include "mxledit/mxl_render.h"
#include "shell/chrome.h"

namespace {

using v8::mxledit::MxlLayout;
using v8::mxledit::MxlRenderer;
using v8::mxledit::toQString;

} // namespace

/// Полотно документа: прокрутка, масштаб (Ctrl+колесо), сетка и области.
/// Геометрия и отрисовка — в `mxledit`, общие с редактором: просмотр обязан
/// показывать то же, что редактор (§5.8 плана).  Имя `MxlCanvas` объявлено в
/// `mxl_view.h`, поэтому класс остаётся в глобальном пространстве имён.
class MxlCanvas : public QAbstractScrollArea {
public:
    explicit MxlCanvas(QWidget* parent = nullptr) : QAbstractScrollArea(parent) {
        setFrameShape(QFrame::NoFrame);
        viewport()->setAutoFillBackground(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        renderer_.setLayout(&layout_);
    }

    void setDocument(const v8::mxl::Document& document) {
        document_ = document;
        layout_.setDocument(&document_);
        renderer_.setLayout(&layout_);
        hasDocument_ = document_.valid;
        message_.clear();
        activeArea_.clear();
        updateScrollBars();
        viewport()->update();
    }

    void setMessage(const QString& message) {
        message_ = message;
        hasDocument_ = false;
        document_ = v8::mxl::Document();
        layout_.setDocument(nullptr);
        updateScrollBars();
        viewport()->update();
    }

    bool hasDocument() const {
        return hasDocument_;
    }
    int rowCount() const {
        return static_cast<int>(document_.rows.size());
    }
    int columnCount() const {
        return std::max(0, document_.maxColumn() + 1);
    }
    const std::vector<v8::mxl::NamedArea>& namedAreas() const {
        return document_.namedAreas;
    }

    void setShowGrid(bool show) {
        showGrid_ = show;
        viewport()->update();
    }
    void setShowAreas(bool show) {
        showAreas_ = show;
        viewport()->update();
    }
    void setActiveArea(const QString& name) {
        activeArea_ = name;
        viewport()->update();
    }

    double zoom() const {
        return zoom_;
    }
    void setZoom(double zoom) {
        const double clamped = std::clamp(zoom, 0.2, 5.0);
        if (std::abs(clamped - zoom_) < 0.0001) {
            return;
        }
        zoom_ = clamped;
        updateScrollBars();
        viewport()->update();
    }
    void zoomIn() {
        setZoom(zoom_ * 1.25);
    }
    void zoomOut() {
        setZoom(zoom_ / 1.25);
    }
    void resetZoom() {
        setZoom(1.0);
    }

    /// Вызывается после изменения масштаба: панель обновляет подпись.
    void setZoomChanged(std::function<void(double)> callback) {
        zoomChanged_ = std::move(callback);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QAbstractScrollArea::resizeEvent(event);
        updateScrollBars();
    }

    void wheelEvent(QWheelEvent* event) override {
        if ((event->modifiers() & Qt::ControlModifier) != 0) {
            const int delta = event->angleDelta().y();
            if (delta > 0) {
                zoomIn();
            } else if (delta < 0) {
                zoomOut();
            }
            event->accept();
            return;
        }
        QAbstractScrollArea::wheelEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(viewport());
        painter.fillRect(viewport()->rect(), Qt::white);
        if (!hasDocument_) {
            if (!message_.isEmpty()) {
                painter.setPen(QColor(120, 120, 120));
                painter.drawText(viewport()->rect().adjusted(16, 16, -16, -16),
                                 Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, message_);
            }
            return;
        }
        const double zoom = zoom_;
        const QPointF offset(horizontalScrollBar()->value() / zoom,
                             verticalScrollBar()->value() / zoom);
        const QRectF visible(offset,
                             QSizeF(viewport()->width() / zoom, viewport()->height() / zoom));
        painter.save();
        painter.scale(zoom, zoom);
        painter.translate(-offset);
        painter.setClipRect(visible);
        if (showGrid_) {
            renderer_.drawGrid(painter, visible);
        }
        renderer_.draw(painter, visible, showAreas_, activeArea_);
        painter.restore();
    }

private:
    void updateScrollBars() {
        if (!hasDocument_) {
            horizontalScrollBar()->setRange(0, 0);
            verticalScrollBar()->setRange(0, 0);
            return;
        }
        const double width = layout_.contentWidth();
        const double height = layout_.contentHeight();
        horizontalScrollBar()->setRange(
            0, std::max(0, static_cast<int>(std::ceil(width * zoom_)) - viewport()->width()));
        verticalScrollBar()->setRange(
            0, std::max(0, static_cast<int>(std::ceil(height * zoom_)) - viewport()->height()));
        horizontalScrollBar()->setPageStep(viewport()->width());
        verticalScrollBar()->setPageStep(viewport()->height());
        horizontalScrollBar()->setSingleStep(20);
        verticalScrollBar()->setSingleStep(20);
        if (zoomChanged_) {
            zoomChanged_(zoom_);
        }
    }

    v8::mxl::Document document_;
    MxlLayout layout_;
    MxlRenderer renderer_;
    bool hasDocument_ = false;
    QString message_;
    bool showGrid_ = true;
    bool showAreas_ = false;
    QString activeArea_;
    double zoom_ = 1.0;
    std::function<void(double)> zoomChanged_;
};

MxlView::MxlView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto* toolbar = new QHBoxLayout();
    toolbar->setSpacing(6);

    auto* zoomOut = new QToolButton(this);
    zoomOut->setText(QStringLiteral("−"));
    zoomOut->setToolTip(QStringLiteral("Уменьшить масштаб"));
    auto* zoomIn = new QToolButton(this);
    zoomIn->setText(QStringLiteral("+"));
    zoomIn->setToolTip(QStringLiteral("Увеличить масштаб"));
    auto* zoomReset = new QToolButton(this);
    zoomReset->setText(QStringLiteral("Сброс"));
    zoomReset->setToolTip(QStringLiteral("Масштаб 100%"));
    zoomLabel_ = new QLabel(QStringLiteral("100%"), this);
    zoomLabel_->setMinimumWidth(48);

    grid_ = new QCheckBox(QStringLiteral("Сетка"), this);
    grid_->setChecked(true);
    areas_ = new QCheckBox(QStringLiteral("Области"), this);
    areaList_ = new QComboBox(this);
    areaList_->setMinimumWidth(180);
    areaList_->setEnabled(false);

    toolbar->addWidget(zoomOut);
    toolbar->addWidget(zoomIn);
    toolbar->addWidget(zoomReset);
    toolbar->addWidget(zoomLabel_);
    toolbar->addSpacing(12);
    toolbar->addWidget(grid_);
    toolbar->addSpacing(8);
    toolbar->addWidget(areas_);
    toolbar->addWidget(areaList_);
    toolbar->addStretch(1);

    canvas_ = new MxlCanvas(this);
    canvas_->setZoomChanged([this](double zoom) {
        const int percent = static_cast<int>(std::lround(zoom * 100.0));
        zoomLabel_->setText(QStringLiteral("%1%").arg(percent));
    });

    hint_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, this);
    hint_->setObjectName(QStringLiteral("contentHint"));
    hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    hint_->setWordWrap(true);

    layout->addLayout(toolbar);
    layout->addWidget(canvas_, 1);
    layout->addWidget(hint_);

    connect(zoomOut, &QToolButton::clicked, canvas_, [this] { canvas_->zoomOut(); });
    connect(zoomIn, &QToolButton::clicked, canvas_, [this] { canvas_->zoomIn(); });
    connect(zoomReset, &QToolButton::clicked, canvas_, [this] { canvas_->resetZoom(); });
    connect(grid_, &QCheckBox::toggled, canvas_, [this](bool on) { canvas_->setShowGrid(on); });
    connect(areas_, &QCheckBox::toggled, canvas_, [this](bool on) { canvas_->setShowAreas(on); });
    connect(areaList_, &QComboBox::currentTextChanged, canvas_,
            [this](const QString& name) { canvas_->setActiveArea(name); });
}

void MxlView::setDocument(const v8::mxl::Document& document, const QString& elementName,
                          const QString& source) {
    canvas_->setDocument(document);
    updateAreaList();
    QString hint = QStringLiteral("Только чтение · табличный документ MXL");
    if (!source.isEmpty()) {
        hint += QLatin1Char(' ') + source;
    }
    if (!elementName.isEmpty()) {
        hint += QStringLiteral(" · элемент ") + elementName;
    }
    hint += QStringLiteral(" · строк: %1, колонок: %2")
                .arg(canvas_->rowCount())
                .arg(canvas_->columnCount());
    hint_->setText(hint);
}

void MxlView::setMessage(const QString& message) {
    canvas_->setMessage(message);
    areaList_->clear();
    areaList_->setEnabled(false);
    areas_->setEnabled(false);
    hint_->clear();
}

int MxlView::rowCount() const {
    return canvas_->rowCount();
}

int MxlView::columnCount() const {
    return canvas_->columnCount();
}

void MxlView::updateAreaList() {
    areaList_->blockSignals(true);
    areaList_->clear();
    const std::vector<v8::mxl::NamedArea>& areas = canvas_->namedAreas();
    for (const v8::mxl::NamedArea& area : areas) {
        areaList_->addItem(toQString(area.name));
    }
    areaList_->blockSignals(false);
    const bool hasAreas = !areas.empty();
    areaList_->setEnabled(hasAreas);
    areas_->setEnabled(hasAreas);
}
