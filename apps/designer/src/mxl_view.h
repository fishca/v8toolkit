#pragma once

#include <QString>
#include <QWidget>

#include "v8/mxl/mxl_document.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QToolButton;

class MxlCanvas;

/// Просмотр табличного документа 1С (MXL) из макета: сетка, объединения,
/// шрифты, цвета, рамки, выравнивание, именованные области и масштаб.
/// Разбор — в `libs/mxl` (ADR-0019), виджет только рисует модель.
class MxlView : public QWidget {
public:
    explicit MxlView(QWidget* parent = nullptr);

    /// Показывает разобранный документ.  `elementName` — элемент базы, из
    /// которого прочитаны данные (для подсказки под панелью); `source` —
    /// откуда взят документ: «из базы» или «XML-выгрузка платформы».
    void setDocument(const v8::mxl::Document& document, const QString& elementName,
                     const QString& source = QStringLiteral("из базы"));
    void setMessage(const QString& message);

    int rowCount() const;
    int columnCount() const;

private:
    void updateAreaList();

    MxlCanvas* canvas_ = nullptr;
    QCheckBox* grid_ = nullptr;
    QCheckBox* areas_ = nullptr;
    QComboBox* areaList_ = nullptr;
    QLabel* zoomLabel_ = nullptr;
    QLabel* hint_ = nullptr;
};
