#include "form_canvas.h"

#include "form_design_common.h"
#include "formui/form_buttons.h"
#include "formui/form_containers.h"
#include "formui/form_fields.h"
#include "formui/form_indicators.h"
#include "formui/form_style.h"
#include "formui/form_table.h"

#include <QDate>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace {

QString captionFor(const v8::formdesign::Element& element,
                   const v8::formdesign::FormDocument& document) {
    if (!element.title.empty()) {
        return v8::formdesign::ui::toQString(element.title);
    }
    if (!element.dataPath.empty()) {
        for (const v8::formdesign::Attribute& attribute : document.attributes) {
            if (attribute.name == element.dataPath) {
                return !attribute.synonym.empty()
                           ? v8::formdesign::ui::toQString(attribute.synonym)
                           : v8::formdesign::ui::toQString(attribute.name);
            }
        }
        return v8::formdesign::ui::toQString(element.dataPath);
    }
    return v8::formdesign::ui::toQString(element.name);
}

} // namespace

class FormCanvas::Host : public QWidget {
public:
    Host(const QString& id, v8::form::ItemType type, QWidget* content, FormCanvas* owner,
         QWidget* parent)
        : QWidget(parent), id_(id), type_(type) {
        setObjectName(QStringLiteral("designHost"));
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        setCursor(Qt::PointingHandCursor);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(3, 3, 3, 3);
        layout->setSpacing(0);
        layout->addWidget(content);
        if (owner != nullptr) {
            selectedCallback_ = [owner](const QString& selectedId) { emit owner->selected(selectedId); };
            dropCallback_ = [owner](const QString& target, const v8::formdesign::ui::PaletteEntry& entry) {
                emit owner->elementDropped(target, static_cast<int>(entry.type),
                                           static_cast<int>(entry.fieldKind),
                                           static_cast<int>(entry.buttonKind));
            };
        }
        if (type == v8::form::ItemType::Group || type == v8::form::ItemType::Table) {
            setAcceptDrops(true);
        }
        setAttribute(Qt::WA_NoSystemBackground, false);
    }

    void setSelected(bool selected) {
        if (selected_ == selected) {
            return;
        }
        selected_ = selected;
        update();
    }

    void setDropTarget(bool active) {
        if (dropTarget_ == active) {
            return;
        }
        dropTarget_ = active;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        const QRect border = rect().adjusted(1, 1, -1, -1);
        if (selected_) {
            QColor fill = v8::formui::style::kFocus;
            fill.setAlpha(16);
            painter.fillRect(border, fill);
            painter.setPen(QPen(v8::formui::style::kFocus, 2));
            painter.drawRect(border);
        }
        if (dropTarget_) {
            painter.setPen(QPen(v8::formui::style::kFocus, 2, Qt::DashLine));
            painter.drawRect(border.adjusted(1, 1, -1, -1));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && selectedCallback_) {
            selectedCallback_(id_);
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (canAccept(event->mimeData())) {
            event->acceptProposedAction();
            setDropTarget(true);
        } else {
            event->ignore();
        }
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (canAccept(event->mimeData())) {
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override {
        setDropTarget(false);
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent* event) override {
        setDropTarget(false);
        v8::formdesign::ui::PaletteEntry entry;
        if (!v8::formdesign::ui::decodeEntry(event->mimeData(), &entry) || !canAccept(event->mimeData())) {
            event->ignore();
            return;
        }
        if (dropCallback_) {
            dropCallback_(id_, entry);
        }
        event->acceptProposedAction();
    }

private:
    bool canAccept(const QMimeData* mime) const {
        v8::formdesign::ui::PaletteEntry entry;
        if (!v8::formdesign::ui::decodeEntry(mime, &entry)) {
            return false;
        }
        if (type_ == v8::form::ItemType::Table) {
            return entry.type == v8::form::ItemType::Column;
        }
        if (type_ == v8::form::ItemType::Group) {
            return v8::formdesign::FormDocument::canContain(type_, entry.type);
        }
        return false;
    }

    QString id_;
    v8::form::ItemType type_;
    bool selected_ = false;
    bool dropTarget_ = false;
    std::function<void(const QString&)> selectedCallback_;
    std::function<void(const QString&, const v8::formdesign::ui::PaletteEntry&)> dropCallback_;
};

class FormCanvas::Page : public QWidget {
public:
    explicit Page(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("formCanvasPage"));
        setAcceptDrops(true);
        setMinimumWidth(600);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && clickCallback_) {
            clickCallback_();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        v8::formdesign::ui::PaletteEntry entry;
        if (v8::formdesign::ui::decodeEntry(event->mimeData(), &entry)) {
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        v8::formdesign::ui::PaletteEntry entry;
        if (v8::formdesign::ui::decodeEntry(event->mimeData(), &entry)) {
            event->acceptProposedAction();
        } else {
            event->ignore();
        }
    }

    void dropEvent(QDropEvent* event) override {
        v8::formdesign::ui::PaletteEntry entry;
        if (!v8::formdesign::ui::decodeEntry(event->mimeData(), &entry)) {
            event->ignore();
            return;
        }
        if (dropCallback_) {
            dropCallback_(entry);
        }
        event->acceptProposedAction();
    }

    std::function<void()> clickCallback_;
    std::function<void(const v8::formdesign::ui::PaletteEntry&)> dropCallback_;
};

FormCanvas::FormCanvas(QWidget* parent) : QScrollArea(parent) {
    setObjectName(QStringLiteral("formCanvasArea"));
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
}

void FormCanvas::setDocument(const v8::formdesign::FormDocument& document) {
    document_ = &document;
    rebuild();
}

void FormCanvas::setSelection(const QString& id) {
    selectedId_ = id;
    for (auto it = hosts_.cbegin(); it != hosts_.cend(); ++it) {
        it.value()->setSelected(it.key() == id);
    }
}

void FormCanvas::refreshAppearance() {
    rebuild();
}

void FormCanvas::clearHosts() {
    hosts_.clear();
}

void FormCanvas::makeInert(QWidget* widget) {
    if (widget == nullptr) {
        return;
    }
    widget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    widget->setFocusPolicy(Qt::NoFocus);
    for (QObject* child : widget->children()) {
        if (auto* childWidget = qobject_cast<QWidget*>(child)) {
            makeInert(childWidget);
        }
    }
}

void FormCanvas::rebuild() {
    if (document_ == nullptr) {
        return;
    }
    if (verticalScrollBar() != nullptr) {
        scrollPosition_ = verticalScrollBar()->value();
    }
    if (QWidget* old = takeWidget()) {
        old->deleteLater();
    }
    page_ = nullptr;
    clearHosts();

    page_ = new Page(this);
    page_->clickCallback_ = [this] {
        selectedId_.clear();
        emit selected(QString());
    };
    page_->dropCallback_ = [this](const v8::formdesign::ui::PaletteEntry& entry) {
        emit elementDropped(QString(), static_cast<int>(entry.type),
                            static_cast<int>(entry.fieldKind),
                            static_cast<int>(entry.buttonKind));
    };
    QPalette colors = page_->palette();
    colors.setColor(QPalette::Window, v8::formui::style::kFormBackground);
    page_->setPalette(colors);
    page_->setAutoFillBackground(true);

    auto* layout = new QVBoxLayout(page_);
    layout->setContentsMargins(22, 18, 22, 22);
    layout->setSpacing(10);

    for (const v8::formdesign::Element& element : document_->items) {
        if (QWidget* widget = buildElement(element)) {
            layout->addWidget(widget);
        }
    }
    if (document_->items.empty()) {
        auto* empty = new v8::formui::Label(
            QStringLiteral("Форма пуста. Перетащите элемент из палитры или дважды "
                           "щёлкните по нему слева."));
        empty->setMuted(true);
        empty->setWordWrap(true);
        layout->addWidget(empty);
    }
    layout->addStretch(1);
    setWidget(page_);
    setSelection(selectedId_);

    const int restore = scrollPosition_;
    QTimer::singleShot(0, this, [this, restore] {
        if (verticalScrollBar() != nullptr) {
            verticalScrollBar()->setValue(restore);
        }
    });
}

QWidget* FormCanvas::buildElement(const v8::formdesign::Element& element) {
    if (document_ == nullptr || element.type == v8::form::ItemType::Column) {
        return nullptr;
    }
    QWidget* content = nullptr;
    switch (element.type) {
    case v8::form::ItemType::Group: {
        auto* group = new v8::formui::Group(
            element.showTitle ? v8::formdesign::ui::toQString(element.title) : QString());
        group->setTitleVisible(element.showTitle);
        group->setFrameVisible(element.representation != v8::form::GroupRepresentation::None);
        group->setCollapsible(element.collapsible);
        QBoxLayout* body = group->contentLayout();
        body->setSpacing(6);
        if (element.layout == v8::formdesign::GroupLayout::Horizontal) {
            auto* row = new QWidget;
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            rowLayout->setSpacing(8);
            for (const v8::formdesign::Element& child : element.children) {
                if (QWidget* childWidget = buildElement(child)) {
                    rowLayout->addWidget(childWidget);
                }
            }
            rowLayout->addStretch(1);
            body->addWidget(row);
        } else {
            for (const v8::formdesign::Element& child : element.children) {
                if (QWidget* childWidget = buildElement(child)) {
                    body->addWidget(childWidget);
                }
            }
        }
        content = group;
        break;
    }
    case v8::form::ItemType::Field: {
        const QString caption = captionFor(element, *document_);
        QWidget* editor = nullptr;
        switch (element.fieldKind) {
        case v8::form::FieldKind::CheckBox:
            content = new v8::formui::CheckBox(caption);
            break;
        case v8::form::FieldKind::RadioButton: {
            auto* radios = new QWidget;
            auto* radioLayout = new QVBoxLayout(radios);
            radioLayout->setContentsMargins(0, 0, 0, 0);
            radioLayout->setSpacing(3);
            if (!caption.isEmpty()) {
                auto* heading = new v8::formui::Label(caption);
                heading->setMuted(true);
                radioLayout->addWidget(heading);
            }
            if (element.choiceItems.empty()) {
                radioLayout->addWidget(new v8::formui::RadioButton(QStringLiteral("Вариант 1")));
            } else {
                bool first = true;
                for (const std::u16string& choice : element.choiceItems) {
                    auto* radio = new v8::formui::RadioButton(
                        v8::formdesign::ui::toQString(choice), radios);
                    radio->setChecked(first);
                    first = false;
                    radioLayout->addWidget(radio);
                }
            }
            content = radios;
            break;
        }
        case v8::form::FieldKind::Label:
            content = new v8::formui::Label(caption);
            content->setMinimumWidth(120);
            break;
        case v8::form::FieldKind::Calendar:
            editor = new v8::formui::DateField;
            static_cast<v8::formui::DateField*>(editor)->setDate(QDate::currentDate());
            editor->setMinimumWidth(160);
            break;
        case v8::form::FieldKind::Input:
        case v8::form::FieldKind::Unknown:
        default:
            editor = new v8::formui::LineEdit;
            editor->setMinimumWidth(220);
            if (element.fieldKind != v8::form::FieldKind::Input &&
                element.fieldKind != v8::form::FieldKind::Unknown) {
                static_cast<v8::formui::LineEdit*>(editor)->setPlaceholderText(
                    v8::formdesign::ui::toQString(
                        v8::form::fieldKindTitle(element.fieldKind)));
            }
            break;
        }

        if (content == nullptr && editor != nullptr) {
            if (element.widthUnits > 0) {
                editor->setFixedWidth(std::clamp(element.widthUnits * 10, 80, 600));
            }
            if (element.titleLocation == v8::form::TitleLocation::None) {
                content = editor;
            } else if (element.titleLocation == v8::form::TitleLocation::Top ||
                       element.titleLocation == v8::form::TitleLocation::Bottom ||
                       element.titleLocation == v8::form::TitleLocation::Right) {
                auto* box = new QWidget;
                QBoxLayout* row = nullptr;
                if (element.titleLocation == v8::form::TitleLocation::Top ||
                    element.titleLocation == v8::form::TitleLocation::Bottom) {
                    row = new QVBoxLayout(box);
                } else {
                    row = new QHBoxLayout(box);
                }
                row->setContentsMargins(0, 0, 0, 0);
                row->setSpacing(4);
                auto* label = new v8::formui::Label(caption + QStringLiteral(":"));
                label->setAlignment(element.titleLocation == v8::form::TitleLocation::Right
                                        ? Qt::AlignRight | Qt::AlignVCenter
                                        : Qt::AlignLeft | Qt::AlignVCenter);
                const bool labelFirst = element.titleLocation != v8::form::TitleLocation::Right &&
                                        element.titleLocation != v8::form::TitleLocation::Bottom;
                if (labelFirst) {
                    row->addWidget(label);
                    row->addWidget(editor);
                } else {
                    row->addWidget(editor);
                    row->addWidget(label);
                }
                row->addStretch(1);
                content = box;
            } else {
                auto* fieldRow = new v8::formui::FieldRow(caption, editor);
                fieldRow->setCaptionWidth(120);
                content = fieldRow;
            }
        }
        break;
    }
    case v8::form::ItemType::Button: {
        auto* button = new v8::formui::Button(captionFor(element, *document_));
        switch (element.buttonKind) {
        case v8::formdesign::ButtonKind::Normal:
            button->setKind(v8::formui::Button::Kind::Normal);
            break;
        case v8::formdesign::ButtonKind::Primary:
            button->setKind(v8::formui::Button::Kind::Primary);
            break;
        case v8::formdesign::ButtonKind::Flat:
            button->setKind(v8::formui::Button::Kind::Flat);
            break;
        }
        button->setMinimumWidth(100);
        button->setMaximumWidth(300);
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        content = button;
        break;
    }
    case v8::form::ItemType::Table: {
        auto* table = new v8::formui::Table;
        QStringList headers;
        for (const v8::formdesign::Element& column : element.children) {
            headers << captionFor(column, *document_);
        }
        table->setColumnCount(headers.size());
        table->setHorizontalHeaderLabels(headers);
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table->setRowCount(3);
        for (int row = 0; row < table->rowCount(); ++row) {
            for (int column = 0; column < table->columnCount(); ++column) {
                table->setItem(row, column, new QTableWidgetItem(QString()));
            }
        }
        table->setFixedHeight(v8::formui::style::kTableHeaderHeight +
                              3 * v8::formui::style::kTableRowHeight + 4);
        table->setMinimumWidth(360);
        content = table;
        break;
    }
    case v8::form::ItemType::Decoration:
        if (element.title.empty()) {
            content = new v8::formui::Separator;
        } else {
            auto* label = new v8::formui::Label(v8::formdesign::ui::toQString(element.title));
            label->setWordWrap(true);
            label->setHeading(element.titleLocation == v8::form::TitleLocation::Top);
            content = label;
        }
        break;
    case v8::form::ItemType::Column:
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        return nullptr;
    }

    if (content == nullptr) {
        return nullptr;
    }
    auto* host = new Host(QString::fromStdString(element.id.toAsciiString()), element.type,
                          content, this, page_);
    makeInert(content);
    hosts_.insert(QString::fromStdString(element.id.toAsciiString()), host);
    return host;
}

