#pragma once

#include <QHash>
#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QString>

#include "mxledit/mxl_layout.h"
#include "v8/mxl/mxl_document.h"

namespace v8::mxledit {

/// Отрисовка табличного документа в координатах документа: ячейки,
/// объединения, рамки, сетка, рисунки, картинки и именованные области.
/// Геометрия приходит из `MxlLayout`, поэтому просмотр (`mxl_view.cpp`) и
/// редактор (`mxl_canvas.cpp`) рисуют один и тот же лист одними и теми же
/// числами.  Перенесено из `MxlRenderer` просмотра (порт qtv8reader, MIT).
class MxlRenderer {
public:
    /// Раскладка и документ живут у владельца: просмотр и редактор сами
    /// решают, когда их заменить, и вызывают `setLayout` после замены.
    void setLayout(const MxlLayout* layout) {
        if (layout_ != layout) {
            pictures_.clear();
        }
        layout_ = layout;
    }
    const MxlLayout* layout() const {
        return layout_;
    }

    /// Видимая часть листа: ячейки, объединения, рисунки и (по флагу) области.
    void draw(QPainter& painter, const QRectF& visible, bool showNamedAreas,
              const QString& activeArea) const;
    /// Сетка пустых ячеек поверх/под содержимым.
    void drawGrid(QPainter& painter, const QRectF& visible) const;

    /// Узоры заливки 1…17: штриховка нужного вида.  Публичная, чтобы редактор
    /// мог показать её в палитре, а тесты — проверить, что виды различаются.
    static void paintPattern(QPainter& painter, const QRectF& rect, int pattern,
                             const QColor& foreground, const QColor& background);

private:
    void drawCell(QPainter& painter, int rowIndex, int column, const v8::mxl::Merge* merge,
                  const v8::mxl::Cell* cell, const v8::mxl::CellFormat* format) const;
    void drawDrawings(QPainter& painter, const QRectF& visible) const;
    void drawBorders(QPainter& painter, const QRectF& rect,
                     const v8::mxl::CellFormat& format) const;
    void drawNamedAreas(QPainter& painter, const QRectF& visible, const QString& activeArea) const;

    /// Байты картинки → изображение (PNG/JPEG и, если собрано с Qt Svg, SVG).
    /// Результат кэшируется: лист перерисовывается на каждое движение мыши, а
    /// декодирование фотографии стоит миллисекунды.
    const QImage* pictureImage(const v8::mxl::Picture& picture) const;

    const MxlLayout* layout_ = nullptr;
    mutable QHash<quint64, QImage> pictures_;
};

} // namespace v8::mxledit
