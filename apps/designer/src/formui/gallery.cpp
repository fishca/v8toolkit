#include "gallery.h"

#include "form_buttons.h"
#include "form_containers.h"
#include "form_fields.h"
#include "form_indicators.h"
#include "form_style.h"
#include "form_table.h"
#include "form_theme.h"

#include <QDate>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

namespace v8::formui {

namespace {

/// Заголовок раздела с пояснением: на эталонной странице контролов 1С
/// разделы подписаны так же — заголовком и одной строкой под ним.
QWidget* section(const QString& title, QWidget* content, const QString& note = QString()) {
    auto* block = new QWidget;
    auto* layout = new QVBoxLayout(block);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* heading = new Label(title);
    heading->setHeading(true);
    layout->addWidget(heading);

    if (!note.isEmpty()) {
        auto* hint = new Label(note);
        hint->setMuted(true);
        hint->setFont(style::font(style::kFontSmallPixels));
        hint->setWordWrap(true);
        layout->addWidget(hint);
    }
    layout->addWidget(content);
    return block;
}

/// Строка поля с фиксированной шириной редактора: в 1С поля одной группы
/// одной ширины, а подписи стоят в общей колонке.
FieldRow* row(const QString& caption, QWidget* editor, int editorWidth = 210,
              int captionWidth = 120) {
    editor->setFixedWidth(editorWidth);
    auto* field = new FieldRow(caption, editor);
    field->setCaptionWidth(captionWidth);
    return field;
}

/// То же, но ширина редактора по содержимому (список переключателей).
FieldRow* rowAuto(const QString& caption, QWidget* editor, int captionWidth = 120) {
    auto* field = new FieldRow(caption, editor);
    field->setCaptionWidth(captionWidth);
    return field;
}

QWidget* fieldsSection() {
    auto* rows = new QWidget;
    auto* layout = new QVBoxLayout(rows);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* text = new LineEdit;
    text->setObjectName(QStringLiteral("demoFocus"));
    text->setText(QStringLiteral("ООО «Ромашка»"));
    layout->addWidget(row(QStringLiteral("Строка"), text));

    auto* number = new LineEdit;
    number->setText(QStringLiteral("1 234,56"));
    number->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    layout->addWidget(row(QStringLiteral("Число"), number));

    auto* date = new DateField;
    date->setDate(QDate(2024, 2, 1));
    layout->addWidget(row(QStringLiteral("Дата"), date));

    auto* combo = new ComboField;
    combo->setItems(
        {QStringLiteral("Реализация"), QStringLiteral("Поступление"), QStringLiteral("Списание")});
    layout->addWidget(row(QStringLiteral("Вид операции"), combo));

    auto* choice = new ChoiceField;
    choice->setItems({QStringLiteral("ООО «Ромашка»"), QStringLiteral("ИП Петров"),
                      QStringLiteral("АО «Вектор»")});
    choice->setCurrentIndex(0);
    layout->addWidget(row(QStringLiteral("Организация"), choice));

    auto* memo = new TextEdit;
    memo->setPlainText(QStringLiteral("Комментарий к документу построчно."));
    memo->setFixedHeight(56);
    layout->addWidget(row(QStringLiteral("Комментарий"), memo));

    auto* code = new LineEdit;
    code->setText(QStringLiteral("000123"));
    code->setReadOnly(true);
    layout->addWidget(row(QStringLiteral("Код"), code));

    return section(QStringLiteral("Поля ввода"), rows,
                   QStringLiteral("строка, число, дата, список, выбор, текст, только чтение"));
}

QWidget* togglesSection() {
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    auto* quick = new CheckBox(QStringLiteral("Быстрый отбор"));
    quick->setChecked(true);
    layout->addWidget(quick);

    auto* totals = new CheckBox(QStringLiteral("Показывать итоги"));
    layout->addWidget(totals);

    auto* radios = new QWidget;
    auto* radioLayout = new QHBoxLayout(radios);
    radioLayout->setContentsMargins(0, 0, 0, 0);
    radioLayout->setSpacing(11);
    auto* first = new RadioButton(QStringLiteral("Первый"), radios);
    auto* second = new RadioButton(QStringLiteral("Второй"), radios);
    second->setChecked(true);
    auto* third = new RadioButton(QStringLiteral("Третий"), radios);
    radioLayout->addWidget(first);
    radioLayout->addWidget(second);
    radioLayout->addWidget(third);
    radioLayout->addStretch(1);
    layout->addWidget(rowAuto(QStringLiteral("Выбор"), radios));

    return section(QStringLiteral("Флажки и переключатели"), content,
                   QStringLiteral("флажок и список выбора, отмеченный акцентной точкой"));
}

QWidget* buttonsSection() {
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* top = new QWidget;
    auto* topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(8);
    auto* primary = new Button(QStringLiteral("Провести и закрыть"));
    primary->setKind(Button::Kind::Primary);
    auto* write = new Button(QStringLiteral("Записать"));
    write->setGlyph(Glyph::Save);
    auto* more = new Button(QStringLiteral("Ещё"));
    more->setDropDown(true);
    auto* help = new Button;
    help->setIconOnly(true);
    help->setGlyph(Glyph::Help);
    topLayout->addWidget(primary);
    topLayout->addWidget(write);
    topLayout->addWidget(more);
    topLayout->addWidget(help);
    topLayout->addStretch(1);
    layout->addWidget(top);

    auto* bottom = new QWidget;
    auto* bottomLayout = new QHBoxLayout(bottom);
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    bottomLayout->setSpacing(10);
    auto* link = new Button(QStringLiteral("Открыть карточку контрагента"));
    link->setKind(Button::Kind::Hyperlink);
    auto* disabled = new Button(QStringLiteral("Недоступна"));
    disabled->setEnabled(false);
    bottomLayout->addWidget(link);
    bottomLayout->addWidget(disabled);
    bottomLayout->addStretch(1);
    layout->addWidget(bottom);

    return section(QStringLiteral("Кнопки"), content,
                   QStringLiteral("обычная, по умолчанию, выпадающая, значок, гиперссылка"));
}

QWidget* indicatorsSection() {
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* progressRow = new QWidget;
    auto* progressLayout = new QHBoxLayout(progressRow);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(10);
    auto* progress = new ProgressBar;
    progress->setValue(65);
    progress->setFixedWidth(170);
    auto* percent = new Label(QStringLiteral("65 %"));
    progressLayout->addWidget(progress);
    progressLayout->addWidget(percent);
    progressLayout->addStretch(1);
    layout->addWidget(rowAuto(QStringLiteral("Индикатор"), progressRow));

    auto* trackRow = new QWidget;
    auto* trackLayout = new QHBoxLayout(trackRow);
    trackLayout->setContentsMargins(0, 0, 0, 0);
    trackLayout->setSpacing(10);
    auto* track = new TrackBar;
    track->setValue(50);
    track->setFixedWidth(170);
    auto* value = new Label(QStringLiteral("50"));
    trackLayout->addWidget(track);
    trackLayout->addWidget(value);
    trackLayout->addStretch(1);
    layout->addWidget(rowAuto(QStringLiteral("Ползунок"), trackRow));

    return section(QStringLiteral("Индикаторы"), content,
                   QStringLiteral("индикатор выполнения и ползунок"));
}

QWidget* commandBarSection() {
    auto* bar = new CommandBar;
    auto* create = new Button(QStringLiteral("Создать"));
    create->setGlyph(Glyph::Create);
    auto* change = new Button(QStringLiteral("Изменить"));
    change->setGlyph(Glyph::Change);
    auto* write = new Button(QStringLiteral("Записать"));
    write->setGlyph(Glyph::Save);
    auto* print = new Button(QStringLiteral("Печать"));
    print->setGlyph(Glyph::Print);
    auto* find = new Button(QStringLiteral("Найти"));
    find->setGlyph(Glyph::Search);
    auto* more = new Button(QStringLiteral("Ещё"));
    more->setGlyph(Glyph::More);
    more->setDropDown(true);

    bar->addButton(create);
    bar->addButton(change);
    bar->addButton(write);
    bar->addSeparator();
    bar->addButton(print);
    bar->addButton(find);
    bar->addStretch();
    bar->addButton(more);

    return section(QStringLiteral("Командная панель"), bar,
                   QStringLiteral("панель команд на листе страницы: плоские кнопки, "
                                  "поля подписи по 12 px, разделитель и «Ещё»"));
}

QWidget* tableSection() {
    auto* table = new Table;
    table->setColumnCount(4);
    table->setHorizontalHeaderLabels({QStringLiteral("Дата"), QStringLiteral("Номер"),
                                      QStringLiteral("Подотчетное лицо"), QStringLiteral("Сумма")});
    table->setRowCount(3);

    struct DemoRow {
        const char* date;
        const char* number;
        const char* person;
        const char* sum;
    };
    const DemoRow rows[] = {
        {"01.02.2024", "ПР-000123", "Иванов И. И.", "12 500,00"},
        {"05.02.2024", "ПР-000124", "Петрова А. С.", "8 300,00"},
        {"12.02.2024", "ПР-000125", "Сидоров П. П.", "25 000,00"},
    };
    for (int rowIndex = 0; rowIndex < 3; ++rowIndex) {
        const QString values[] = {
            QString::fromUtf8(rows[rowIndex].date), QString::fromUtf8(rows[rowIndex].number),
            QString::fromUtf8(rows[rowIndex].person), QString::fromUtf8(rows[rowIndex].sum)};
        for (int column = 0; column < 4; ++column) {
            auto* item = new QTableWidgetItem(values[column]);
            item->setTextAlignment(column == 3 ? (Qt::AlignRight | Qt::AlignVCenter)
                                               : (Qt::AlignLeft | Qt::AlignVCenter));
            table->setItem(rowIndex, column, item);
        }
    }
    table->setColumnWidth(0, 92);
    table->setColumnWidth(1, 104);
    table->setColumnWidth(3, 112);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->selectRow(1);
    table->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table->setFixedHeight(style::kTableHeaderHeight + 3 * style::kTableRowHeight + 4);

    return section(QStringLiteral("Таблица"), table,
                   QStringLiteral("шапка, выделенная строка и числа по правому краю"));
}

QWidget* groupsSection() {
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto* group = new Group(QStringLiteral("Сведения о контрагенте"));
    auto* groupRows = group->contentLayout();
    groupRows->setSpacing(6);
    auto* inn = new LineEdit;
    inn->setText(QStringLiteral("7707083893"));
    groupRows->addWidget(row(QStringLiteral("ИНН"), inn, 180, 80));
    auto* kpp = new LineEdit;
    kpp->setText(QStringLiteral("770701001"));
    groupRows->addWidget(row(QStringLiteral("КПП"), kpp, 180, 80));
    layout->addWidget(group);

    auto* extra = new Group(QStringLiteral("Дополнительно"));
    extra->setCollapsible(true);
    auto* extraCheck = new CheckBox(QStringLiteral("Показывать в списке"));
    extraCheck->setChecked(true);
    extra->contentLayout()->addWidget(extraCheck);
    layout->addWidget(extra);

    return section(QStringLiteral("Группы"), content,
                   QStringLiteral("обычная группа и свёртываемая — нажмите на её заголовок"));
}

QWidget* pagesSection() {
    auto* tabs = new TabWidget;
    tabs->setFixedHeight(100);

    auto* first = new QWidget;
    auto* firstLayout = new QVBoxLayout(first);
    firstLayout->setContentsMargins(10, 9, 10, 9);
    firstLayout->setSpacing(6);
    auto* document = new LineEdit;
    document->setText(QStringLiteral("Авансовый отчёт № 12"));
    firstLayout->addWidget(row(QStringLiteral("Документ"), document, 200, 80));
    firstLayout->addStretch(1);
    tabs->addTab(first, QStringLiteral("Авансы"));

    auto* second = new QWidget;
    auto* secondLayout = new QVBoxLayout(second);
    secondLayout->setContentsMargins(10, 9, 10, 9);
    auto* secondHint = new Label(QStringLiteral("Здесь будет список товаров."));
    secondHint->setMuted(true);
    secondLayout->addWidget(secondHint);
    secondLayout->addStretch(1);
    tabs->addTab(second, QStringLiteral("Товары"));

    auto* third = new QWidget;
    auto* thirdLayout = new QVBoxLayout(third);
    thirdLayout->setContentsMargins(10, 9, 10, 9);
    auto* thirdHint = new Label(QStringLiteral("Прочие данные страницы."));
    thirdHint->setMuted(true);
    thirdLayout->addWidget(thirdHint);
    thirdLayout->addStretch(1);
    tabs->addTab(third, QStringLiteral("Прочее"));

    return section(QStringLiteral("Страницы"), tabs,
                   QStringLiteral("закладки-коробки, как в 1С: рамка, неоткрытая заливка "
                                  "#EBEBEB, открытая — листом страницы, линия ленты "
                                  "прерывается под открытой закладкой"));
}

QWidget* labelsSection() {
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* top = new QWidget;
    auto* topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(12);
    auto* picture = new Picture;
    picture->setPixmap(QPixmap(QStringLiteral(":/icons/v8toolkit_32.png")));
    picture->setFixedSize(32, 32);
    auto* captions = new QWidget;
    auto* captionsLayout = new QVBoxLayout(captions);
    captionsLayout->setContentsMargins(0, 0, 0, 0);
    captionsLayout->setSpacing(2);
    auto* heading = new Label(QStringLiteral("Заголовок надписи"));
    heading->setHeading(true);
    auto* text = new Label(QStringLiteral("Обычная надпись-декорация"));
    auto* link = new Label(QStringLiteral("Гиперссылка на карточку"));
    link->setLink(true);
    captionsLayout->addWidget(heading);
    captionsLayout->addWidget(text);
    captionsLayout->addWidget(link);
    topLayout->addWidget(picture);
    topLayout->addWidget(captions);
    topLayout->addStretch(1);
    layout->addWidget(top);

    layout->addWidget(new Separator);

    return section(QStringLiteral("Надписи и картинка"), content,
                   QStringLiteral("заголовок, декорация, гиперссылка и поле картинки 32×32"));
}

} // namespace

ControlGallery::ControlGallery(QWidget* parent) : QWidget(parent) {
    setAutoFillBackground(true);

    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->viewport()->setAutoFillBackground(true);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll_);

    buildPage();
}

void ControlGallery::buildPage() {
    QPalette pagePalette = palette();
    pagePalette.setColor(QPalette::Window, style::kFormBackground);
    QPalette viewportPalette = scroll_->viewport()->palette();
    viewportPalette.setColor(QPalette::Window, style::kFormBackground);
    scroll_->viewport()->setPalette(viewportPalette);

    auto* page = new QWidget;
    page->setAutoFillBackground(true);
    page->setPalette(pagePalette);
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(24, 14, 24, 18);
    pageLayout->setSpacing(0);

    auto* title = new Label(QStringLiteral("Элементы управления форм"));
    title->setTitle(true);
    pageLayout->addWidget(title);
    pageLayout->addSpacing(3);

    auto* subtitle = new Label(QStringLiteral(
        "Своя библиотека контролов управляемой формы: скруглённые поля, плоские кнопки, "
        "флажки, таблица и закладки нарисованы вручную, а не системным стилем Windows. "
        "Гамма формы и светлая или тёмная половина меняют всю страницу сразу, включая "
        "оттенок текста; «Сделать основной» запоминает выбор для следующих запусков."));
    subtitle->setMuted(true);
    subtitle->setFont(style::font(style::kFontSmallPixels));
    subtitle->setWordWrap(true);
    pageLayout->addWidget(subtitle);
    pageLayout->addSpacing(10);

    // Выбор гаммы: подписи-кнопки вместо выпадающего списка, чтобы палитра
    // была видна прямо в переключателе, а активная гамма — главной кнопкой.
    auto* themePicker = new QWidget;
    auto* pickerLayout = new QVBoxLayout(themePicker);
    pickerLayout->setContentsMargins(0, 0, 0, 0);
    pickerLayout->setSpacing(6);

    // Светлая/тёмная половина гаммы: переключатель стоит первым, потому что
    // он меняет поверхность, а гамма — только оттенок поверх неё.
    auto* modeRow = new QWidget;
    auto* modeLayout = new QHBoxLayout(modeRow);
    modeLayout->setContentsMargins(0, 0, 0, 0);
    modeLayout->setSpacing(6);
    auto* modeCaption = new Label(QStringLiteral("Оформление:"), modeRow);
    modeCaption->setBold(true);
    modeLayout->addWidget(modeCaption);
    const auto addModeChip = [&](Appearance mode, const QString& text) {
        auto* chip = new Button(text, modeRow);
        if (appearance() == mode) {
            chip->setKind(Button::Kind::Primary);
        }
        QObject::connect(chip, &QAbstractButton::clicked, this, [this, mode] {
            if (appearance() == mode) {
                return;
            }
            setAppearance(mode);
            saveAppearance(mode);
            emit appearanceChanged();
            QTimer::singleShot(0, this, &ControlGallery::rebuild);
        });
        modeLayout->addWidget(chip);
    };
    addModeChip(Appearance::Light, QStringLiteral("Светлая"));
    addModeChip(Appearance::Dark, QStringLiteral("Тёмная"));
    modeLayout->addStretch(1);
    pickerLayout->addWidget(modeRow);

    auto* chipsRow = new QWidget;
    auto* chips = new QHBoxLayout(chipsRow);
    chips->setContentsMargins(0, 0, 0, 0);
    chips->setSpacing(6);
    auto* caption = new Label(QStringLiteral("Гамма:"), chipsRow);
    caption->setBold(true);
    chips->addWidget(caption);
    for (const Theme& theme : themes()) {
        auto* chip = new Button(theme.name, chipsRow);
        chip->setObjectName(QStringLiteral("themeChip_") + theme.id);
        if (theme.id == currentTheme().id) {
            chip->setKind(Button::Kind::Primary);
        }
        const QString id = theme.id;
        QObject::connect(chip, &QAbstractButton::clicked, this, [this, id] { selectTheme(id); });
        chips->addWidget(chip);
    }
    chips->addStretch(1);
    pickerLayout->addWidget(chipsRow);

    auto* noteRow = new QWidget;
    auto* note = new QHBoxLayout(noteRow);
    note->setContentsMargins(0, 0, 0, 0);
    note->setSpacing(10);
    auto* description = new Label(currentTheme().description, noteRow);
    description->setMuted(true);
    description->setFont(style::font(style::kFontSmallPixels));
    description->setWordWrap(true);
    note->addWidget(description, 1);

    mainThemeLabel_ = new Label(QString(), noteRow);
    mainThemeLabel_->setMuted(true);
    mainThemeLabel_->setFont(style::font(style::kFontSmallPixels));
    note->addWidget(mainThemeLabel_);

    auto* makeMain = new Button(QStringLiteral("Сделать основной"), noteRow);
    makeMain->setObjectName(QStringLiteral("makeMainThemeButton"));
    QObject::connect(makeMain, &QAbstractButton::clicked, this, [this] {
        saveThemeAsDefault(currentTheme().id);
        updateMainThemeLabel();
    });
    note->addWidget(makeMain);
    pickerLayout->addWidget(noteRow);

    pageLayout->addWidget(themePicker);
    pageLayout->addSpacing(14);
    updateMainThemeLabel();

    auto* columns = new QHBoxLayout;
    columns->setSpacing(36);

    auto* left = new QVBoxLayout;
    left->setSpacing(14);
    left->addWidget(fieldsSection());
    left->addWidget(togglesSection());
    left->addWidget(buttonsSection());
    left->addWidget(indicatorsSection());
    left->addStretch(1);

    auto* right = new QVBoxLayout;
    right->setSpacing(14);
    right->addWidget(commandBarSection());
    right->addWidget(tableSection());
    right->addWidget(groupsSection());
    right->addWidget(pagesSection());
    right->addWidget(labelsSection());
    right->addStretch(1);

    columns->addLayout(left, 5);
    columns->addLayout(right, 6);
    pageLayout->addLayout(columns);

    auto* hint = new Label(
        QStringLiteral("Элементы живые: флажок переключается, список и календарь открываются, "
                       "таблица выделяет строку, свёртываемая группа закрывается по заголовку. "
                       "Гамма применяется ко всей странице сразу."));
    hint->setMuted(true);
    hint->setFont(style::font(style::kFontSmallPixels));
    hint->setWordWrap(true);
    pageLayout->addSpacing(10);
    pageLayout->addWidget(hint);
    pageLayout->addStretch(1);

    scroll_->setWidget(page);
    focusTarget_ = page->findChild<QWidget*>(QStringLiteral("demoFocus"));
}

void ControlGallery::selectTheme(const QString& id) {
    if (id == currentTheme().id) {
        return;
    }
    if (!setTheme(id)) {
        return;
    }
    emit themeChanged();
    // Кнопка-переключатель живёт внутри пересоздаваемой страницы: удалять её
    // прямо из обработчика clicked нельзя, поэтому пересборка — следующим
    // шагом цикла событий.
    QTimer::singleShot(0, this, &ControlGallery::rebuild);
}

void ControlGallery::refreshAppearance() {
    rebuild();
}

void ControlGallery::rebuild() {
    scrollPosition_ = scroll_->verticalScrollBar()->value();
    if (QWidget* old = scroll_->takeWidget()) {
        old->deleteLater();
    }
    focusTarget_ = nullptr;
    buildPage();
    if (focusTarget_ != nullptr) {
        focusTarget_->setFocus(Qt::OtherFocusReason);
    }
    const int position = scrollPosition_;
    QTimer::singleShot(0, this,
                       [this, position] { scroll_->verticalScrollBar()->setValue(position); });
}

void ControlGallery::updateMainThemeLabel() {
    if (mainThemeLabel_ == nullptr) {
        return;
    }
    const Theme* theme = findTheme(savedThemeId());
    const QString name = theme != nullptr ? theme->name : savedThemeId();
    mainThemeLabel_->setText(QStringLiteral("Основная: %1").arg(name));
}

void ControlGallery::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (focusTarget_ != nullptr) {
        focusTarget_->setFocus(Qt::OtherFocusReason);
    }
}

} // namespace v8::formui
