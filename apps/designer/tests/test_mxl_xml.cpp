#include <cstdint>
#include <string>
#include <vector>

#include "mxledit/mxl_xml.h"
#include "test_framework.h"

namespace {

/// Минимальная выгрузка платформы: две группы колонок, ячейка с текстом и
/// параметр с расшифровкой, повторяющиеся пустые строки, форматы с
/// выравниванием/рамкой/цветом/числовым форматом, объединение, область и
/// рисунок (последний в модель не переносится).
constexpr char16_t kTemplateXml[] = uR"XML(<?xml version="1.0" encoding="UTF-8"?>
<document xmlns="http://v8.1c.ru/8.2/data/spreadsheet"
          xmlns:v8="http://v8.1c.ru/8.1/data/core"
          xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
	<columns>
		<size>3</size>
		<columnsItem>
			<index>1</index>
			<column><formatIndex>1</formatIndex></column>
		</columnsItem>
	</columns>
	<columns>
		<id>11111111-1111-4111-8111-111111111111</id>
		<size>3</size>
		<columnsItem>
			<index>1</index>
			<column><formatIndex>1</formatIndex></column>
		</columnsItem>
		<columnsItem>
			<index>2</index>
			<column><formatIndex>2</formatIndex></column>
		</columnsItem>
	</columns>
	<rowsItem>
		<index>0</index>
		<row>
			<columnsID>11111111-1111-4111-8111-111111111111</columnsID>
			<formatIndex>1</formatIndex>
			<c>
				<c>
					<f>1</f>
					<tl>
						<v8:item>
							<v8:lang>ru</v8:lang>
							<v8:content>Итого</v8:content>
						</v8:item>
					</tl>
				</c>
			</c>
			<c>
				<i>2</i>
				<c>
					<f>3</f>
					<parameter>Сумма</parameter>
					<detailParameter>Таблица.Сумма</detailParameter>
				</c>
			</c>
		</row>
	</rowsItem>
	<rowsItem>
		<index>1</index>
		<indexTo>2</indexTo>
		<row>
			<formatIndex>2</formatIndex>
			<empty>true</empty>
		</row>
	</rowsItem>
	<line width="1" gap="false"><style>Solid</style></line>
	<line width="0" gap="false"><style>None</style></line>
	<font faceName="Arial" height="9" bold="true" italic="false" underline="false"
	      strikeout="false"/>
	<format>
		<font>0</font>
		<width>100</width>
		<height>51</height>
		<horizontalAlignment>Center</horizontalAlignment>
		<verticalAlignment>Center</verticalAlignment>
		<textPlacement>Wrap</textPlacement>
		<border>0</border>
		<leftBorder>1</leftBorder>
		<backColor>#FFFFFF</backColor>
		<markNegatives>true</markNegatives>
	</format>
	<format>
		<fillType>Template</fillType>
		<format>
			<v8:item>
				<v8:lang>ru</v8:lang>
				<v8:content>ЧЦ=15; ЧДЦ=2</v8:content>
			</v8:item>
		</format>
	</format>
	<format>
		<fillType>Parameter</fillType>
	</format>
	<merge><r>0</r><c>0</c><w>2</w><h>2</h></merge>
	<namedItem xsi:type="NamedItemCells">
		<name>Шапка</name>
		<area>
			<type>Rows</type>
			<beginRow>0</beginRow>
			<endRow>2</endRow>
			<beginColumn>-1</beginColumn>
			<endColumn>-1</endColumn>
		</area>
	</namedItem>
	<drawing>
		<drawingType>Text</drawingType>
	</drawing>
</document>)XML";

} // namespace

V8_TEST(mxl_xml_parse_platform_dump) {
    v8::mxl::Document document;
    std::vector<std::u16string> warnings;
    std::u16string error;
    CHECK(v8::mxledit::parseTemplateXml(kTemplateXml, &document, &warnings, &error));
    CHECK(error.empty());
    CHECK(document.valid);
    CHECK(document.rowCount() == 3);
    CHECK(document.maxColumn() == 2);

    // Шрифты: пункты выгрузки → десятые доли пункта модели.
    CHECK(document.fonts.size() == 1u);
    if (document.fonts.size() == 1u) {
        CHECK(document.fonts.front().family == u"Arial");
        CHECK(document.fonts.front().sizeTenthPt == 90);
        CHECK(document.fonts.front().bold);
    }
    // Линии: `Solid` и `None` — виды 1 и 0.
    CHECK(document.lines.size() == 2u);
    if (document.lines.size() == 2u) {
        CHECK(document.lines[0].kind == 1);
        CHECK(document.lines[0].thickness == 1);
        CHECK(document.lines[1].kind == 0);
    }
    // Форматы: 1-based индекс, рамки, выравнивание, цвет и числовой формат.
    CHECK(document.formats.size() == 3u);
    if (document.formats.size() == 3u) {
        const v8::mxl::CellFormat& format = document.formats.front();
        CHECK(format.font == 0);
        CHECK(format.width == 100);
        CHECK(format.height == 51);
        CHECK(format.hAlign == 6);
        CHECK(format.vAlign == 24);
        CHECK(format.textControl == 3);
        CHECK(format.borderLeft == 1);
        CHECK(format.borderTop == 0);
        CHECK(format.markNegatives);
        CHECK(format.bgColor >= 0);
        CHECK(format.numberFormat == -1);
        CHECK(document.formats[1].numberFormat == 0);
    }
    CHECK(document.dataFormats.size() == 1u);
    if (document.dataFormats.size() == 1u) {
        CHECK(document.dataFormats.front().language == u"ru");
        CHECK(document.dataFormats.front().pattern == u"ЧЦ=15; ЧДЦ=2");
    }
    // Цвет собирается в таблицу документа как RGB (белый: COLORREF 0xFFFFFF).
    CHECK(document.colors.size() == 1u);
    if (document.colors.size() == 1u) {
        CHECK(document.colors.front().isRgb());
        CHECK(document.colors.front().rgb == 0xFFFFFFu);
    }

    // Строки: 0 — с ячейками, 1 и 2 — повтор пустой строки из `<indexTo>`.
    CHECK(document.rows[0].format == 1);
    CHECK(document.rows[0].cells.size() == 2u);
    if (document.rows[0].cells.size() == 2u) {
        const v8::mxl::Cell& textCell = document.rows[0].cells[0].second;
        CHECK(document.rows[0].cells[0].first == 0);
        CHECK(textCell.fill == v8::mxl::CellFill::Text);
        CHECK(textCell.text == u"Итого");
        CHECK(textCell.language == u"ru");
        CHECK(textCell.format == 1);
        const v8::mxl::Cell& parameterCell = document.rows[0].cells[1].second;
        CHECK(document.rows[0].cells[1].first == 2);
        CHECK(parameterCell.fill == v8::mxl::CellFill::Parameter);
        CHECK(parameterCell.text == u"Сумма");
        CHECK(parameterCell.details == u"Таблица.Сумма");
        CHECK(parameterCell.language.empty());
    }
    CHECK(document.rows[1].index == 1);
    CHECK(document.rows[1].cells.empty());
    CHECK(document.rows[2].index == 2);
    CHECK(document.rows[2].cells.empty());

    // Группы колонок: блок без `id` — по умолчанию, с `id` — дополнительная;
    // строка ссылается на неё через `<columnsID>`.
    CHECK(document.extraGroups.size() == 1u);
    if (document.extraGroups.size() == 1u) {
        CHECK(document.extraGroups.front().guid == u"11111111-1111-4111-8111-111111111111");
        CHECK(document.extraGroups.front().columns.size() == 2u);
    }
    CHECK(!document.defaultGroup.columns.empty());
    CHECK(document.rowGroups.size() == 1u);
    if (document.rowGroups.size() == 1u) {
        CHECK(document.rowGroups.front().first == 0);
        CHECK(document.rowGroups.front().second == 0);
    }

    // Объединение и область.
    CHECK(document.merges.size() == 1u);
    if (document.merges.size() == 1u) {
        CHECK(document.merges.front().left == 0);
        CHECK(document.merges.front().top == 0);
        CHECK(document.merges.front().right == 1);
        CHECK(document.merges.front().bottom == 1);
    }
    CHECK(document.namedAreas.size() == 1u);
    if (document.namedAreas.size() == 1u) {
        CHECK(document.namedAreas.front().name == u"Шапка");
        CHECK(document.namedAreas.front().type == v8::mxl::NamedArea::Type::Rows);
        CHECK(document.namedAreas.front().top == 0);
        CHECK(document.namedAreas.front().bottom == 2);
        CHECK(document.namedAreas.front().left == -1);
        CHECK(document.namedAreas.front().right == -1);
    }
    // Рисунок переносится в модель: вид читается, координат в фикстуре нет.
    CHECK(document.drawings.size() == 1u);
    if (document.drawings.size() == 1u) {
        CHECK(document.drawings.front().kind == v8::mxl::DrawingKind::Text);
        CHECK(document.drawings.front().colStart == 0);
    }
    CHECK(warnings.empty());
}

V8_TEST(mxl_xml_parses_drawings_and_pictures) {
    constexpr char16_t kPictureXml[] = uR"XML(<?xml version="1.0" encoding="UTF-8"?>
<document xmlns="http://v8.1c.ru/8.2/data/spreadsheet"
          xmlns:v8="http://v8.1c.ru/8.1/data/core">
	<columns>
		<size>1</size>
	</columns>
	<drawing>
		<drawingType>Picture</drawingType>
		<id>5</id>
		<formatIndex>0</formatIndex>
		<beginRow>31</beginRow>
		<beginRowOffset>39</beginRowOffset>
		<endRow>86</endRow>
		<endRowOffset>0</endRowOffset>
		<beginColumn>1</beginColumn>
		<beginColumnOffset>27</beginColumnOffset>
		<endColumn>32</endColumn>
		<endColumnOffset>42</endColumnOffset>
		<autoSize>false</autoSize>
		<pictureSize>Stretch</pictureSize>
		<pictureIndex>1</pictureIndex>
	</drawing>
	<picture>
		<index>0</index>
		<picture t="false">QUJD</picture>
	</picture>
</document>)XML";

    v8::mxl::Document document;
    std::u16string error;
    CHECK(v8::mxledit::parseTemplateXml(kPictureXml, &document, nullptr, &error));
    CHECK(error.empty());
    CHECK_EQ(document.pictures.size(), 1u);
    CHECK(document.pictures.front().data == std::vector<std::uint8_t>({0x41, 0x42, 0x43}));
    CHECK_EQ(document.drawings.size(), 1u);
    const v8::mxl::Drawing& drawing = document.drawings.front();
    CHECK_EQ(drawing.kind, v8::mxl::DrawingKind::Picture);
    CHECK_EQ(drawing.id, 5);
    CHECK_EQ(drawing.colStart, 1);
    CHECK_EQ(drawing.rowStart, 31);
    CHECK_EQ(drawing.colEnd, 32);
    CHECK_EQ(drawing.rowEnd, 86);
    CHECK_EQ(drawing.offsetLeft, 27);
    CHECK_EQ(drawing.offsetTop, 39);
    CHECK_EQ(drawing.offsetRight, 42);
    CHECK_EQ(drawing.picture, 1);
    CHECK_EQ(drawing.pictureSize, 1);
}

V8_TEST(mxl_xml_rejects_foreign_xml) {
    v8::mxl::Document document;
    std::u16string error;
    CHECK(!v8::mxledit::parseTemplateXml(u"<Form><Name>Форма</Name></Form>", &document, nullptr,
                                         &error));
    CHECK(!error.empty());
    CHECK(!v8::mxledit::parseTemplateXml(u"<document><broken></document>", &document, nullptr,
                                         &error));
    CHECK(!error.empty());
}
