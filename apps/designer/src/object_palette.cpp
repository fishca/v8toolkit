#include "object_palette.h"

#include <QAbstractItemView>
#include <QColor>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include "formui/form_style.h"
#include "shell/fluent.h"

namespace {

QLabel* mutedLabel(QWidget* parent, const QString& text = QString()) {
    auto* label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral("color: ") + v8::shell::tokens().secondary.name());
    return label;
}

} // namespace

namespace {

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

} // namespace

ObjectPalette::ObjectPalette(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout();
    title_ = new QLabel(this);
    title_->setFont(v8::formui::style::font(18, true));
    title_->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kHeading.name());

    // Виджет пока только читает: редактирование появится на следующем этапе,
    // и подпись честно говорит, что поля неактивны (ADR-0018).
    badge_ = mutedLabel(this, QStringLiteral("режим просмотра"));
    badge_->setToolTip(
        QStringLiteral("Свойства объекта пока читаются только для просмотра.\n"
                       "Редактирование и сохранение в базу появятся на следующем этапе."));

    header->addWidget(title_);
    header->addStretch();
    header->addWidget(badge_);

    subtitle_ = mutedLabel(this);

    sections_ = new QListWidget(this);
    sections_->setObjectName(QStringLiteral("objectSections"));
    sections_->setFixedWidth(160);
    sections_->setFrameShape(QFrame::NoFrame);

    pages_ = new QStackedWidget(this);

    placeholder_ = mutedLabel(this, QStringLiteral("Выберите объект в дереве метаданных."));

    auto* body = new QHBoxLayout();
    body->setSpacing(12);
    body->addWidget(sections_);
    body->addWidget(pages_, 1);

    layout->addLayout(header);
    layout->addWidget(subtitle_);
    layout->addLayout(body, 1);
    layout->addWidget(placeholder_);

    connect(sections_, &QListWidget::currentRowChanged, this,
            [this](int row) { showSection(row); });

    clear();
}

void ObjectPalette::clear() {
    title_->setText(QStringLiteral("Свойства объекта"));
    badge_->setVisible(false);
    subtitle_->clear();
    subtitle_->setVisible(false);
    sections_->clear();
    while (pages_->count() > 0) {
        QWidget* page = pages_->widget(0);
        pages_->removeWidget(page);
        page->deleteLater();
    }
    sections_->setVisible(false);
    pages_->setVisible(false);
    placeholder_->setVisible(true);
}

void ObjectPalette::setView(const v8::metadata::cf::ObjectView& view) {
    clear();
    title_->setText(toQString(view.title));
    badge_->setVisible(true);
    subtitle_->setText(view.collectionTitle.empty()
                           ? QString()
                           : QStringLiteral("Коллекция «%1»").arg(toQString(view.collectionTitle)));
    subtitle_->setVisible(!view.collectionTitle.empty());

    const auto addPage = [this](const v8::metadata::cf::PropertySection& section) {
        auto* table = new QTableWidget(0, 2, this);
        table->setHorizontalHeaderLabels({QStringLiteral("Свойство"), QStringLiteral("Значение")});
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
        table->horizontalHeader()->setStretchLastSection(true);
        table->setColumnWidth(0, 250);
        table->verticalHeader()->setVisible(false);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        // Палитра в режиме просмотра — справочная таблица, а не список
        // действий: синяя заливка выбранной строки (Windows 11) делала из неё
        // самый яркий объект экрана, хотя читать нужно значения. Как и в 1С,
        // строка не выделяется и не забирает клавиатурный фокус.
        table->setSelectionMode(QAbstractItemView::NoSelection);
        table->setFocusPolicy(Qt::NoFocus);
        // При наведении ячейка тоже не заливается акцентным синим Windows 11:
        // подсветка ничего не сообщает, а синий перетягивает внимание
        // с значений.
        table->setStyleSheet(QStringLiteral("QTableView::item:hover { background: transparent; }"));
        table->setAlternatingRowColors(true);
        table->setShowGrid(false);
        table->setWordWrap(false);
        for (const v8::metadata::cf::PropertyRow& row : section.rows) {
            addTableRow(table, row, 0);
        }
        pages_->addWidget(table);
        new QListWidgetItem(toQString(section.title), sections_);
    };

    for (const v8::metadata::cf::PropertySection& section : view.sections) {
        if (section.isEmpty()) {
            continue;
        }
        addPage(section);
    }

    sections_->setVisible(sections_->count() > 0);
    pages_->setVisible(sections_->count() > 0);
    placeholder_->setVisible(sections_->count() == 0);
    if (!sections_->count()) {
        return;
    }
    sections_->setCurrentRow(0);
    showSection(0);
}

void ObjectPalette::addTableRow(QTableWidget* table, const v8::metadata::cf::PropertyRow& row,
                                int depth) {
    const int index = table->rowCount();
    table->insertRow(index);

    // 1C вкладывает реквизиты табличной части под самой табличной частью:
    // отступ показывает вложенность, а рамка таблицы остаётся плоской.
    QString name = toQString(row.title);
    if (depth > 0) {
        name.prepend(QString(depth * 4, QLatin1Char(' ')));
    }
    auto* nameItem = new QTableWidgetItem(name);
    auto* valueItem = new QTableWidgetItem(toQString(row.value));
    nameItem->setToolTip(name);
    valueItem->setToolTip(toQString(row.value));
    if (!row.children.empty()) {
        // Заголовок вложенной группы (табличная часть) отличается от своих
        // реквизитов начертанием, иначе отступ читается как ошибка выравнивания.
        QFont bold = nameItem->font();
        bold.setBold(true);
        nameItem->setFont(bold);
    }
    if (row.value.empty()) {
        valueItem->setText(QStringLiteral("—"));
        // Цвет берётся из палитры таблицы: при смене темы он не останется
        // светло-серым на тёмном фоне.
        QFont italic = valueItem->font();
        italic.setItalic(true);
        valueItem->setFont(italic);
    }
    table->setItem(index, 0, nameItem);
    table->setItem(index, 1, valueItem);

    for (const v8::metadata::cf::PropertyRow& child : row.children) {
        addTableRow(table, child, depth + 1);
    }
}

void ObjectPalette::showSection(int index) {
    if (index < 0 || index >= pages_->count()) {
        return;
    }
    pages_->setCurrentIndex(index);
}

void ObjectPalette::refreshAppearance() {
    if (title_ != nullptr) {
        title_->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kHeading.name());
    }
    const QString muted = QStringLiteral("color: ") + v8::shell::tokens().secondary.name();
    for (QLabel* label : {badge_, subtitle_, placeholder_}) {
        if (label != nullptr) {
            label->setStyleSheet(muted);
        }
    }
    for (int index = 0; index < pages_->count(); ++index) {
        if (QWidget* page = pages_->widget(index)) {
            page->update();
        }
    }
    update();
}
