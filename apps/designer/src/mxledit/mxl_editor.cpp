#include "mxledit/mxl_editor.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QSaveFile>
#include <QSplitter>
#include <QStyle>
#include <QToolButton>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>

#include "mxledit/mxl_dialogs.h"
#include "mxledit/mxl_layout.h"
#include "shell/chrome.h"

namespace v8::mxledit {
namespace {

QString toQStringError(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

/// Сколько строк документа на самом деле занято содержимым.
QString sizeText(const v8::mxl::Document& document) {
    return QStringLiteral("строк: %1, колонок: %2")
        .arg(static_cast<qlonglong>(document.rows.size()))
        .arg(std::max(0, document.maxColumn() + 1));
}

/// Имя резервной копии рядом с файлом: `<файл>.bak-ГГГГММДД-ЧЧММСС` — то же,
/// что у `v8tool mxl save` (ADR-0126).  Если копия с этой секундой уже есть,
/// добавляется `-2`, `-3`…, чтобы не затереть предыдущую.
QString backupPathFor(const QString& path) {
    const QString stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString candidate = path + QStringLiteral(".bak-") + stamp;
    int suffix = 2;
    while (QFileInfo::exists(candidate)) {
        candidate = path + QStringLiteral(".bak-") + stamp + QStringLiteral("-%1").arg(suffix);
        ++suffix;
    }
    return candidate;
}

/// Нужна ли копия перед перезаписью: файл существует и его содержимое
/// отличается от того, что собираемся записать.  Совпадающие байты — не
/// повод плодить копии: «сохранил без правок» не должен трогать каталог.
bool needsBackup(const QString& path, const std::vector<std::uint8_t>& bytes) {
    if (!QFileInfo::exists(path)) {
        return false;
    }
    QFile existing(path);
    if (!existing.open(QIODevice::ReadOnly)) {
        // Прочитать не смогли — копию всё равно не сделать; пусть запись
        // провалится с понятной ошибкой ниже, чем молча потерять старый файл.
        return true;
    }
    const QByteArray current = existing.readAll();
    const QByteArray expected(reinterpret_cast<const char*>(bytes.data()),
                              static_cast<qsizetype>(bytes.size()));
    return current != expected;
}


} // namespace

/// Одна правка модели в undo-стеке: «до» и «после» участка.  Правку применяет
/// `MxlEditor::runEdit` до постановки команды, поэтому первый `redo()` стека
/// ничего не делает — иначе правка применилась бы дважды.
class MxlEditCommand : public QUndoCommand {
public:
    MxlEditCommand(MxlEditor* owner, const QString& text, v8::mxl::DocumentSnapshot before,
                   v8::mxl::DocumentSnapshot after)
        : QUndoCommand(text), owner_(owner), before_(std::move(before)), after_(std::move(after)) {}

    void redo() override {
        if (firstRedo_) {
            firstRedo_ = false;
            return;
        }
        owner_->restoreSnapshot(after_, text());
    }

    void undo() override {
        owner_->restoreSnapshot(before_, text());
    }

private:
    MxlEditor* owner_ = nullptr;
    v8::mxl::DocumentSnapshot before_;
    v8::mxl::DocumentSnapshot after_;
    bool firstRedo_ = true;
};

MxlEditor::MxlEditor(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("mxlEditor"));
    buildUi();
    session_ = std::make_unique<v8::mxl::EditSession>();
    canvas_->setHost(this);
    updateTitle();
    updateActions();
}

MxlEditor::~MxlEditor() {
    if (undo_ != nullptr) {
        undo_->blockSignals(true);
    }
}

void MxlEditor::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(4);

    undo_ = new QUndoStack(this);
    undo_->setUndoLimit(100);
    // Холст создаётся до кнопок панели: их обработчики работают с ним.
    canvas_ = new MxlEditCanvas(this);
    connect(canvas_, &MxlEditCanvas::selectionChanged, this, [this] {
        updateFormatBar();
        updateStatus();
    });
    connect(canvas_, &MxlEditCanvas::zoomChanged, this, [this](double zoom) {
        if (zoomLabel_ != nullptr) {
            zoomLabel_->setText(QStringLiteral("%1%").arg(qRound(zoom * 100.0)));
        }
    });

    auto* toolbar = new QHBoxLayout();
    toolbar->setSpacing(4);
    const auto addButton = [this, toolbar](const QString& text, const QString& tip,
                                           const QString& name) {
        auto* button = new QToolButton(this);
        button->setObjectName(name);
        button->setText(text);
        button->setToolTip(tip);
        button->setAutoRaise(true);
        toolbar->addWidget(button);
        return button;
    };
    undoButton_ =
        addButton(QString(), QStringLiteral("Отменить (Ctrl+Z)"), QStringLiteral("mxlUndo"));
    // Значки берутся у стиля: у текстовых стрелок «↶» в шрифте offscreen-сборки
    // нет глифа, и кнопка выглядела пустой (ADR-0128 — снимок это показывает).
    undoButton_->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
    redoButton_ =
        addButton(QString(), QStringLiteral("Повторить (Ctrl+Y)"), QStringLiteral("mxlRedo"));
    redoButton_->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
    connect(undoButton_, &QToolButton::clicked, this, [this] { undo(); });
    connect(redoButton_, &QToolButton::clicked, this, [this] { redo(); });

    auto* mergeButton =
        addButton(QStringLiteral("Объединить"), QStringLiteral("Объединить выделенные ячейки"),
                  QStringLiteral("mxlMerge"));
    auto* unmergeButton =
        addButton(QStringLiteral("Разъединить"), QStringLiteral("Разъединить объединение"),
                  QStringLiteral("mxlUnmerge"));
    connect(mergeButton, &QToolButton::clicked, canvas_, [this] { canvas_->mergeCells(); });
    connect(unmergeButton, &QToolButton::clicked, canvas_, [this] { canvas_->unmergeCells(); });

    auto* rowAboveButton =
        addButton(QStringLiteral("+Строка"), QStringLiteral("Вставить строки выше выделения"),
                  QStringLiteral("mxlInsertRow"));
    auto* rowBelowButton =
        addButton(QStringLiteral("Строка+"), QStringLiteral("Вставить строки ниже выделения"),
                  QStringLiteral("mxlInsertRowBelow"));
    auto* rowRemoveButton =
        addButton(QStringLiteral("−Строка"), QStringLiteral("Удалить выделенные строки"),
                  QStringLiteral("mxlRemoveRow"));
    auto* columnLeftButton =
        addButton(QStringLiteral("+Колонка"), QStringLiteral("Вставить колонки левее выделения"),
                  QStringLiteral("mxlInsertColumn"));
    auto* columnRightButton =
        addButton(QStringLiteral("Колонка+"), QStringLiteral("Вставить колонки правее выделения"),
                  QStringLiteral("mxlInsertColumnRight"));
    auto* columnRemoveButton =
        addButton(QStringLiteral("−Колонка"), QStringLiteral("Удалить выделенные колонки"),
                  QStringLiteral("mxlRemoveColumn"));
    connect(rowAboveButton, &QToolButton::clicked, canvas_, [this] { canvas_->insertRows(true); });
    connect(rowBelowButton, &QToolButton::clicked, canvas_, [this] { canvas_->insertRows(false); });
    connect(rowRemoveButton, &QToolButton::clicked, canvas_, [this] { canvas_->removeRows(); });
    connect(columnLeftButton, &QToolButton::clicked, canvas_,
            [this] { canvas_->insertColumns(true); });
    connect(columnRightButton, &QToolButton::clicked, canvas_,
            [this] { canvas_->insertColumns(false); });
    connect(columnRemoveButton, &QToolButton::clicked, canvas_,
            [this] { canvas_->removeColumns(); });

    auto* rowHeightButton = addButton(QStringLiteral("Высота…"), QStringLiteral("Высота строки"),
                                      QStringLiteral("mxlRowHeight"));
    auto* columnWidthButton = addButton(QStringLiteral("Ширина…"), QStringLiteral("Ширина колонки"),
                                        QStringLiteral("mxlColumnWidth"));
    connect(rowHeightButton, &QToolButton::clicked, this, [this] { openRowHeightDialog(); });
    connect(columnWidthButton, &QToolButton::clicked, this, [this] { openColumnWidthDialog(); });

    auto* printButton =
        addButton(QStringLiteral("Печать…"), QStringLiteral("Параметры печати макета"),
                  QStringLiteral("mxlPrintSettings"));
    connect(printButton, &QToolButton::clicked, this, [this] { openPrintDialog(); });

    auto* drawingButton =
        addButton(QStringLiteral("Рисунок…"),
                  QStringLiteral("Прямоугольник, надпись или линия по выделению"),
                  QStringLiteral("mxlDrawing"));
    connect(drawingButton, &QToolButton::clicked, this, [this] { openDrawingDialog(); });

    auto* pictureButton =
        addButton(QStringLiteral("Картинка…"),
                  QStringLiteral("Вставить изображение (PNG, JPEG, SVG) по выделению"),
                  QStringLiteral("mxlPicture"));
    connect(pictureButton, &QToolButton::clicked, this, [this] { openPictureDialog(); });

    auto* breakButton = addButton(QStringLiteral("Разрыв"),
                                  QStringLiteral("Разрыв страницы перед выделенной строкой"),
                                  QStringLiteral("mxlPageBreak"));
    connect(breakButton, &QToolButton::clicked, canvas_, [this] { canvas_->togglePageBreak(); });

    auto* groupButton = addButton(QStringLiteral("Группировать"),
                                  QStringLiteral("Сгруппировать выделенные строки"),
                                  QStringLiteral("mxlGroup"));
    connect(groupButton, &QToolButton::clicked, canvas_, [this] { canvas_->groupSelectedRows(); });
    auto* ungroupButton = addButton(QStringLiteral("Снять группировку"),
                                    QStringLiteral("Снять группировки с выделенных строк"),
                                    QStringLiteral("mxlUngroup"));
    connect(ungroupButton, &QToolButton::clicked, canvas_,
            [this] { canvas_->ungroupSelectedRows(); });

    auto* groupColumnsButton =
        addButton(QStringLiteral("Группировать колонки"),
                  QStringLiteral("Сгруппировать выделенные колонки"), QStringLiteral("mxlGroupCols"));
    connect(groupColumnsButton, &QToolButton::clicked, canvas_,
            [this] { canvas_->groupSelectedColumns(); });
    auto* ungroupColumnsButton = addButton(
        QStringLiteral("Снять группировку колонок"),
        QStringLiteral("Снять группировки с выделенных колонок"),
        QStringLiteral("mxlUngroupCols"));
    connect(ungroupColumnsButton, &QToolButton::clicked, canvas_,
            [this] { canvas_->ungroupSelectedColumns(); });

    auto* previewButton = addButton(QStringLiteral("Просмотр…"),
                                    QStringLiteral("Предпросмотр печати с разрывами страниц"),
                                    QStringLiteral("mxlPrintPreview"));
    connect(previewButton, &QToolButton::clicked, this, [this] { openPreviewDialog(); });

    toolbar->addStretch(1);

    formatBar_ = new MxlFormatBar(this);
    formatBar_->setPatchHandler([this](const v8::mxl::FormatPatch& patch, const QString& title) {
        canvas_->applyFormat(patch, title);
    });
    formatBar_->setDialogHandler([this](MxlFormatDialog dialog) { openDialog(dialog); });

    auto* zoomOut = addButton(QStringLiteral("−"), QStringLiteral("Уменьшить масштаб"),
                              QStringLiteral("mxlZoomOut"));
    auto* zoomIn = addButton(QStringLiteral("+"), QStringLiteral("Увеличить масштаб"),
                             QStringLiteral("mxlZoomIn"));
    zoomLabel_ = new QLabel(QStringLiteral("100%"), this);
    zoomLabel_->setMinimumWidth(44);
    toolbar->addWidget(zoomLabel_);
    connect(zoomOut, &QToolButton::clicked, this, [this] { canvas_->zoomOut(); });
    connect(zoomIn, &QToolButton::clicked, this, [this] { canvas_->zoomIn(); });

    showAreas_ = new QCheckBox(QStringLiteral("Области"), this);
    toolbar->addWidget(showAreas_);
    connect(showAreas_, &QCheckBox::toggled, this, [this](bool on) { canvas_->setShowAreas(on); });

    auto* gridCheck = new QCheckBox(QStringLiteral("Сетка"), this);
    gridCheck->setObjectName(QStringLiteral("mxlGrid"));
    gridCheck->setChecked(true);
    toolbar->addWidget(gridCheck);
    connect(gridCheck, &QCheckBox::toggled, this, [this](bool on) { canvas_->setShowGrid(on); });

    layout->addLayout(toolbar);
    layout->addWidget(formatBar_);

    areaList_ = new QListWidget(this);
    areaList_->setObjectName(QStringLiteral("mxlAreaList"));
    areaList_->setMinimumWidth(190);
    areaList_->setMaximumWidth(280);
    connect(areaList_, &QListWidget::itemSelectionChanged, this, [this] {
        if (updating_) {
            return;
        }
        const QListWidgetItem* item = areaList_->currentItem();
        canvas_->setActiveArea(item != nullptr ? item->data(Qt::UserRole).toString() : QString());
    });
    connect(areaList_, &QListWidget::itemDoubleClicked, this, [this] { selectAreaFromList(); });

    auto* areaPanel = new QWidget(this);
    auto* areaLayout = new QVBoxLayout(areaPanel);
    areaLayout->setContentsMargins(0, 0, 0, 0);
    areaLayout->setSpacing(4);
    auto* areaTitle =
        v8::shell::label(QStringLiteral("Области"), v8::shell::LabelRole::Section, areaPanel);
    areaLayout->addWidget(areaTitle);
    areaLayout->addWidget(areaList_, 1);
    auto* areaButtons = new QHBoxLayout();
    areaButtons->setSpacing(4);
    const auto addAreaButton = [this, areaPanel, areaButtons](const QString& text,
                                                              const QString& tip) {
        auto* button = new QToolButton(areaPanel);
        button->setText(text);
        button->setToolTip(tip);
        areaButtons->addWidget(button);
        return button;
    };
    auto* addAreaButton1 =
        addAreaButton(QStringLiteral("Добавить…"), QStringLiteral("Добавить область по выделению"));
    auto* editAreaButton = addAreaButton(QStringLiteral("Свойства…"),
                                         QStringLiteral("Изменить имя и границы области"));
    auto* removeAreaButton =
        addAreaButton(QStringLiteral("Удалить"), QStringLiteral("Удалить область"));
    connect(addAreaButton1, &QToolButton::clicked, this, [this] { addAreaFromSelection(); });
    connect(editAreaButton, &QToolButton::clicked, this, [this] { editAreaFromList(); });
    connect(removeAreaButton, &QToolButton::clicked, this, [this] { removeAreaFromList(); });
    areaLayout->addLayout(areaButtons);
    auto* areaHint = v8::shell::label(
        QStringLiteral("Область — это имя диапазона для печати и доступа из кода."),
        v8::shell::LabelRole::Hint, areaPanel);
    areaHint->setWordWrap(true);
    areaLayout->addWidget(areaHint);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(canvas_);
    splitter->addWidget(areaPanel);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    layout->addWidget(splitter, 1);

    auto* status = new QHBoxLayout();
    status->setSpacing(12);
    positionLabel_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, this);
    positionLabel_->setObjectName(QStringLiteral("mxlPosition"));
    hintLabel_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, this);
    hintLabel_->setObjectName(QStringLiteral("mxlHint"));
    hintLabel_->setWordWrap(false);
    status->addWidget(positionLabel_);
    status->addWidget(hintLabel_, 1);
    layout->addLayout(status);

    connect(undo_, &QUndoStack::canUndoChanged, this, [this](bool canUndo) {
        updateActions();
        emit canUndoChanged(canUndo);
    });
    connect(undo_, &QUndoStack::canRedoChanged, this, [this](bool canRedo) {
        updateActions();
        emit canRedoChanged(canRedo);
    });
    connect(undo_, &QUndoStack::cleanChanged, this, [this](bool clean) {
        if (clean && session_) {
            // Все правки отменены: документ снова равен исходному, и писатель
            // вернёт байты как пришли (§5.4 плана).
            session_->markClean();
        }
        updateTitle();
        emit dirtyChanged(!clean);
    });
    connect(undo_, &QUndoStack::indexChanged, this, [this](int) { updateTitle(); });
}

// --- документ ---------------------------------------------------------------

bool MxlEditor::loadFile(const QString& path, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось открыть файл: %1").arg(path);
        }
        return false;
    }
    const QByteArray content = file.readAll();
    file.close();
    const std::vector<std::uint8_t> bytes(content.begin(), content.end());
    if (!loadBytes(bytes, QFileInfo(path).fileName(), error)) {
        return false;
    }
    filePath_ = path;
    title_ = QFileInfo(path).fileName();
    updateTitle();
    return true;
}

bool MxlEditor::loadBytes(std::span<const std::uint8_t> bytes, const QString& elementName,
                          QString* error) {
    auto session = std::make_unique<v8::mxl::EditSession>();
    std::u16string message;
    if (!v8::mxl::EditSession::open(bytes, session.get(), &message)) {
        if (error != nullptr) {
            *error = toQStringError(message);
        }
        return false;
    }
    session_ = std::move(session);
    elementName_ = elementName;
    if (!elementName.isEmpty()) {
        title_ = elementName;
    }
    updating_ = true;
    undo_->clear();
    undo_->setClean();
    updating_ = false;
    canvas_->refresh();
    canvas_->setFocus();
    updateAreaList();
    updateFormatBar();
    updateStatus();
    updateTitle();
    updateActions();
    return true;
}

void MxlEditor::newDocument(int rows, int columns) {
    auto session = std::make_unique<v8::mxl::EditSession>();
    std::u16string error;
    if (!v8::mxl::EditSession::createEmpty(rows, columns, session.get(), &error)) {
        editStatus(QStringLiteral("Не удалось создать макет: ") + toQStringError(error));
        return;
    }
    session_ = std::move(session);
    filePath_.clear();
    elementName_.clear();
    title_ = QStringLiteral("Новый макет");
    updating_ = true;
    undo_->clear();
    undo_->setClean();
    updating_ = false;
    canvas_->refresh();
    canvas_->setFocus();
    updateAreaList();
    updateFormatBar();
    updateStatus();
    updateTitle();
    updateActions();
}

bool MxlEditor::save(QString* error) {
    if (saveHandler_) {
        return saveHandler_(error);
    }
    if (filePath_.isEmpty()) {
        return saveAs(suggestedPath(), error);
    }
    return saveAs(filePath_, error);
}

void MxlEditor::setSaveHandler(std::function<bool(QString* error)> handler) {
    saveHandler_ = std::move(handler);
}

bool MxlEditor::saveAs(const QString& path, QString* error) {
    std::vector<std::uint8_t> bytes;
    if (!toBytes(&bytes, error)) {
        return false;
    }
    // Перезапись существующего файла без копии запрещена: макет мог быть
    // открыт из базы или собран долгой правкой, и «сохранить» не должно
    // оставлять человека без прежней версии (§4.3 плана).
    QString backup;
    if (needsBackup(path, bytes)) {
        backup = backupPathFor(path);
        if (!QFile::copy(path, backup)) {
            if (error != nullptr) {
                *error = QStringLiteral("Не удалось создать резервную копию: %1").arg(backup);
            }
            return false;
        }
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось записать файл: %1").arg(path);
        }
        return false;
    }
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()));
    if (!file.commit()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось записать файл: %1").arg(path);
        }
        return false;
    }
    markSavedBytes(std::move(bytes));
    filePath_ = path;
    title_ = QFileInfo(path).fileName();
    updateTitle();
    if (!backup.isEmpty()) {
        emit statusMessage(
            QStringLiteral("Сохранено, резервная копия: %1").arg(QFileInfo(backup).fileName()));
    }
    return true;
}

bool MxlEditor::toBytes(std::vector<std::uint8_t>* bytes, QString* error) {
    if (bytes == nullptr || !session_) {
        if (error != nullptr) {
            *error = QStringLiteral("Макет не открыт");
        }
        return false;
    }
    std::u16string message;
    if (!session_->toBytes(bytes, &message, v8::mxl::WriteOptions{})) {
        if (error != nullptr) {
            *error = toQStringError(message);
        }
        return false;
    }
    return true;
}

void MxlEditor::markSavedBytes(std::vector<std::uint8_t> bytes) {
    if (session_) {
        session_->markSaved(std::move(bytes));
    }
    if (undo_ != nullptr) {
        undo_->setClean();
    }
    updateTitle();
    emit dirtyChanged(false);
}

void MxlEditor::setTitle(const QString& title) {
    title_ = title;
    updateTitle();
}

QString MxlEditor::displayTitle() const {
    const QString base = title_.isEmpty() ? QStringLiteral("Макет") : title_;
    return isDirty() ? base + QStringLiteral(" *") : base;
}

bool MxlEditor::isDirty() const {
    return undo_ != nullptr && !undo_->isClean();
}

bool MxlEditor::canUndo() const {
    return undo_ != nullptr && undo_->canUndo();
}

bool MxlEditor::canRedo() const {
    return undo_ != nullptr && undo_->canRedo();
}

bool MxlEditor::hasDocument() const {
    return session_ != nullptr && session_->document().valid;
}

void MxlEditor::undo() {
    if (undo_ != nullptr) {
        undo_->undo();
    }
}

void MxlEditor::redo() {
    if (undo_ != nullptr) {
        undo_->redo();
    }
}

void MxlEditor::focusCanvas() {
    canvas_->setFocus();
}

bool MxlEditor::goTo(const QString& address) {
    return canvas_->goTo(address);
}

QString MxlEditor::dump() const {
    QStringList lines;
    if (!session_ || !session_->document().valid) {
        return lines.join(QLatin1Char('\n'));
    }
    const v8::mxl::Document& document = session_->document();
    lines << QStringLiteral("document\t%1\t%2\t%3")
                 .arg(document.versionMajor)
                 .arg(document.versionMinor)
                 .arg(document.versionSub);
    lines << QStringLiteral("size\t%1\t%2")
                 .arg(static_cast<qlonglong>(document.rows.size()))
                 .arg(std::max(0, document.maxColumn() + 1));
    lines << canvas_->layoutDump();
    for (const v8::mxl::Row& row : document.rows) {
        for (const auto& cell : row.cells) {
            QString text = QString::fromStdU16String(cell.second.text);
            text.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
            lines << QStringLiteral("text\t%1\t%2\t%3")
                         .arg(cellName(row.index, cell.first))
                         .arg(static_cast<int>(cell.second.fill))
                         .arg(text);
        }
    }
    for (const v8::mxl::NamedArea& area : document.namedAreas) {
        lines << QStringLiteral("area\t%1\t%2\t%3\t%4")
                     .arg(QString::fromStdU16String(area.name))
                     .arg(area.top)
                     .arg(area.left)
                     .arg(area.bottom);
    }
    return lines.join(QLatin1Char('\n'));
}

// --- правка -----------------------------------------------------------------

const v8::mxl::Document& MxlEditor::editDocument() const {
    static const v8::mxl::Document empty;
    return session_ != nullptr ? session_->document() : empty;
}

bool MxlEditor::runEdit(const QString& title, int firstRow, int lastRow, const EditBody& body,
                        QString* error) {
    if (!session_ || !session_->document().valid) {
        if (error != nullptr) {
            *error = QStringLiteral("Макет не открыт");
        }
        return false;
    }
    v8::mxl::DocumentSnapshot before = session_->snapshot(firstRow, lastRow);
    std::u16string message;
    if (!body(*session_, &message)) {
        if (error != nullptr) {
            *error = toQStringError(message);
        }
        return false;
    }
    v8::mxl::DocumentSnapshot after = session_->snapshot(firstRow, lastRow);
    undo_->push(new MxlEditCommand(this, title, std::move(before), std::move(after)));
    return true;
}

void MxlEditor::restoreSnapshot(const v8::mxl::DocumentSnapshot& snapshot, const QString& title) {
    if (!session_) {
        return;
    }
    std::u16string message;
    if (!session_->restore(snapshot, &message)) {
        editStatus(toQStringError(message));
        return;
    }
    canvas_->refresh();
    updateAreaList();
    updateFormatBar();
    updateStatus();
    editStatus(title);
}

void MxlEditor::editStatus(const QString& text) {
    if (hintLabel_ != nullptr) {
        hintLabel_->setText(text);
    }
    emit statusMessage(text);
}

void MxlEditor::editApplied() {
    canvas_->refresh();
    updateAreaList();
    updateFormatBar();
    updateStatus();
}

void MxlEditor::undoRequested() {
    undo();
}

void MxlEditor::redoRequested() {
    redo();
}

void MxlEditor::goToRequested() {
    bool ok = false;
    const QString address = QInputDialog::getText(
        this, QStringLiteral("Перейти"), QStringLiteral("Ячейка или диапазон (A1, A1:C3):"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || address.trimmed().isEmpty()) {
        return;
    }
    if (!canvas_->goTo(address)) {
        editStatus(QStringLiteral("Не адрес: ") + address);
    }
}

// --- панели -----------------------------------------------------------------

void MxlEditor::updateTitle() {
    emit titleChanged();
}

void MxlEditor::updateActions() {
    if (undoButton_ != nullptr) {
        undoButton_->setEnabled(canUndo());
    }
    if (redoButton_ != nullptr) {
        redoButton_->setEnabled(canRedo());
    }
}

void MxlEditor::activeFormatAndFont(v8::mxl::CellFormat* format, v8::mxl::FontSpec* font) const {
    if (format == nullptr || font == nullptr) {
        return;
    }
    *format = canvas_->activeFormat();
    const v8::mxl::Document& document = editDocument();
    if (format->font >= 0 && format->font < static_cast<int>(document.fonts.size())) {
        *font = document.fonts[static_cast<std::size_t>(format->font)];
        return;
    }
    if (!document.fonts.empty()) {
        *font = document.fonts.front();
        return;
    }
    font->family = u"Arial";
    font->sizeTenthPt = kStandardFontTenthPt;
}

void MxlEditor::updateFormatBar() {
    if (formatBar_ == nullptr) {
        return;
    }
    v8::mxl::CellFormat format;
    v8::mxl::FontSpec font;
    activeFormatAndFont(&format, &font);
    formatBar_->setFormat(editDocument(), format, font);
}

void MxlEditor::updateStatus() {
    if (positionLabel_ == nullptr) {
        return;
    }
    const v8::mxl::Document& document = editDocument();
    if (!document.valid) {
        positionLabel_->setText(QStringLiteral("Документ не открыт"));
        return;
    }
    positionLabel_->setText(canvas_->selectionText() + QStringLiteral(" · ") + sizeText(document));
}

void MxlEditor::updateAreaList() {
    if (areaList_ == nullptr) {
        return;
    }
    updating_ = true;
    const QString active = areaList_->currentItem() != nullptr
                               ? areaList_->currentItem()->data(Qt::UserRole).toString()
                               : QString();
    areaList_->clear();
    if (session_ != nullptr && session_->document().valid) {
        for (const v8::mxl::NamedArea& area : session_->document().namedAreas) {
            const QString name = toQString(area.name);
            auto* item = new QListWidgetItem(name, areaList_);
            item->setData(Qt::UserRole, name);
            item->setToolTip(QString::fromStdU16String(area.boundsText()));
        }
    }
    for (int index = 0; index < areaList_->count(); ++index) {
        if (areaList_->item(index)->data(Qt::UserRole).toString() == active) {
            areaList_->setCurrentRow(index);
            break;
        }
    }
    updating_ = false;
}

// --- диалоги ----------------------------------------------------------------

void MxlEditor::openDialog(MxlFormatDialog dialog) {
    switch (dialog) {
    case MxlFormatDialog::CellFormat: {
        v8::mxl::CellFormat format;
        v8::mxl::FontSpec font;
        activeFormatAndFont(&format, &font);
        MxlCellFormatDialog formatDialog(editDocument(), format, font, this);
        if (formatDialog.exec() == QDialog::Accepted) {
            canvas_->applyFormat(formatDialog.patch(), QStringLiteral("Формат ячейки"));
        }
        break;
    }
    case MxlFormatDialog::NumberFormat:
        openNumberDialog();
        break;
    case MxlFormatDialog::Fill:
        openFillDialog();
        break;
    }
}

void MxlEditor::openNumberDialog() {
    const v8::mxl::Document& document = editDocument();
    const v8::mxl::CellFormat format = canvas_->activeFormat();
    std::u16string pattern;
    if (const v8::mxl::DataFormat* dataFormat = document.dataFormatAt(format.numberFormat);
        dataFormat != nullptr) {
        pattern = dataFormat->pattern;
    }
    MxlNumberFormatDialog dialog(pattern, format.markNegatives, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    v8::mxl::FormatPatch patch;
    if (dialog.isNone()) {
        patch.clearNumberFormat = true;
    } else {
        patch.numberSet = true;
        patch.numberPattern = dialog.pattern();
        patch.numberLanguage = u"ru";
    }
    patch.markNegatives = dialog.markNegatives();
    canvas_->applyFormat(patch, QStringLiteral("Числовой формат"));
}

void MxlEditor::openFillDialog() {
    const v8::mxl::Cell* cell =
        editDocument().cellAt(canvas_->activeRow(), canvas_->activeColumn());
    const v8::mxl::CellFill fill = cell != nullptr ? cell->fill : v8::mxl::CellFill::Text;
    const QString text = cell != nullptr ? toQString(cell->text) : QString();
    const QString details = cell != nullptr ? toQString(cell->details) : QString();
    MxlFillDialog dialog(fill, text, details, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    canvas_->setFill(dialog.fill(), dialog.text(), dialog.details());
}

void MxlEditor::openPrintDialog() {
    const v8::mxl::PrintSettings settings = editDocument().printSettings;
    MxlPrintDialog dialog(settings, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const v8::mxl::PrintSettings prepared = dialog.settings();
    runEdit(
        QStringLiteral("Параметры печати"), 0, -1,
        [prepared](v8::mxl::EditSession& session, std::u16string* error) {
            return session.setPrintSettings(prepared, error);
        },
        nullptr);
    editApplied();
}

void MxlEditor::openRowHeightDialog() {
    const int current = canvas_->activeRowHeight();
    bool ok = false;
    const int height =
        QInputDialog::getInt(this, QStringLiteral("Высота строки"),
                             QStringLiteral("Высота в 1/288 дюйма (0 — по содержимому):"),
                             current > 0 ? current : 0, 0, 100000, 10, &ok);
    if (!ok) {
        return;
    }
    canvas_->setRowHeight(height);
}

void MxlEditor::openColumnWidthDialog() {
    const int current = canvas_->activeColumnWidth();
    bool ok = false;
    const int width =
        QInputDialog::getInt(this, QStringLiteral("Ширина колонки"),
                             QStringLiteral("Ширина в 1/8 ширины символа (0 — по содержимому):"),
                             current > 0 ? current : 0, 0, 10000, 5, &ok);
    if (!ok) {
        return;
    }
    canvas_->setColumnWidth(width);
}

void MxlEditor::openDrawingDialog() {
    const MxlSelection selection = canvas_->selection();
    MxlDrawingDialog dialog(std::min(selection.top, selection.bottom),
                            std::min(selection.left, selection.right),
                            std::max(selection.top, selection.bottom),
                            std::max(selection.left, selection.right), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    v8::mxl::Drawing drawing =
        v8::mxl::drawingForRange(dialog.kind(), {dialog.top(), dialog.left()},
                                 {dialog.bottom(), dialog.right()});
    drawing.text = fromQString(dialog.text());
    drawing.autoSize = dialog.autoSize();
    canvas_->insertDrawing(drawing);
}

void MxlEditor::openPictureDialog() {
    if (!hasDocument()) {
        return;
    }
    MxlPictureDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    canvas_->insertPicture(dialog.data(), dialog.pictureSize(),
                           QFileInfo(dialog.filePath()).fileName());
}

void MxlEditor::openPreviewDialog() {
    if (!hasDocument()) {
        editStatus(QStringLiteral("Табличный документ не открыт"));
        return;
    }
    MxlPrintPreviewDialog dialog(editDocument(), this);
    dialog.exec();
    editStatus(dialog.pageSummary());
}

QPixmap MxlEditor::grabPrintPreview(QString* error) {
    if (!hasDocument()) {
        if (error != nullptr) {
            *error = QStringLiteral("Табличный документ не открыт");
        }
        return QPixmap();
    }
    MxlPrintPreviewDialog dialog(editDocument(), this);
    dialog.show();
    QApplication::processEvents();
    const QPixmap pixmap = dialog.grab();
    dialog.close();
    if (pixmap.isNull() && error != nullptr) {
        *error = QStringLiteral("предпросмотр печати не отрисован");
    }
    return pixmap;
}

// --- области ----------------------------------------------------------------

void MxlEditor::addAreaFromSelection() {
    if (!hasDocument()) {
        return;
    }
    const MxlSelection selection = canvas_->selection();
    QString suggested = QStringLiteral("Область1");
    for (int number = 1; number < 1000; ++number) {
        const QString candidate = QStringLiteral("Область%1").arg(number);
        bool used = false;
        for (const v8::mxl::NamedArea& area : editDocument().namedAreas) {
            if (toQString(area.name) == candidate) {
                used = true;
                break;
            }
        }
        if (!used) {
            suggested = candidate;
            break;
        }
    }
    MxlAreaDialog dialog(suggested, selection.top, selection.left, selection.bottom,
                         selection.right, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    v8::mxl::NamedArea area;
    area.name = dialog.areaName().toStdU16String();
    area.type = dialog.type();
    switch (area.type) {
    case v8::mxl::NamedArea::Type::Rows:
        area.top = dialog.top();
        area.bottom = dialog.bottom();
        break;
    case v8::mxl::NamedArea::Type::Columns:
        area.left = dialog.left();
        area.right = dialog.right();
        break;
    case v8::mxl::NamedArea::Type::Rectangle:
    case v8::mxl::NamedArea::Type::Unknown:
        area.top = dialog.top();
        area.left = dialog.left();
        area.bottom = dialog.bottom();
        area.right = dialog.right();
        break;
    }
    QString error;
    if (!runEdit(
            QStringLiteral("Добавить область"), 0, -1,
            [area](v8::mxl::EditSession& session, std::u16string* message) {
                return session.addArea(area, message);
            },
            &error)) {
        editStatus(error);
        return;
    }
    editApplied();
}

void MxlEditor::editAreaFromList() {
    const QListWidgetItem* item = areaList_->currentItem();
    if (item == nullptr || !hasDocument()) {
        return;
    }
    const QString name = item->data(Qt::UserRole).toString();
    const v8::mxl::NamedArea* existing = nullptr;
    for (const v8::mxl::NamedArea& area : editDocument().namedAreas) {
        if (toQString(area.name) == name) {
            existing = &area;
            break;
        }
    }
    if (existing == nullptr) {
        return;
    }
    const v8::mxl::NamedArea original = *existing;
    MxlAreaDialog dialog(
        name, original.top < 0 ? 0 : original.top, original.left < 0 ? 0 : original.left,
        original.bottom < 0 ? 0 : original.bottom, original.right < 0 ? 0 : original.right, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    v8::mxl::NamedArea area;
    area.name = dialog.areaName().toStdU16String();
    area.type = dialog.type();
    area.guid = original.guid;
    switch (area.type) {
    case v8::mxl::NamedArea::Type::Rows:
        area.top = dialog.top();
        area.bottom = dialog.bottom();
        break;
    case v8::mxl::NamedArea::Type::Columns:
        area.left = dialog.left();
        area.right = dialog.right();
        break;
    case v8::mxl::NamedArea::Type::Rectangle:
    case v8::mxl::NamedArea::Type::Unknown:
        area.top = dialog.top();
        area.left = dialog.left();
        area.bottom = dialog.bottom();
        area.right = dialog.right();
        break;
    }
    QString error;
    if (!runEdit(
            QStringLiteral("Свойства области"), 0, -1,
            [original, area](v8::mxl::EditSession& session, std::u16string* message) {
                if (!session.removeArea(original.name, message)) {
                    return false;
                }
                return session.addArea(area, message);
            },
            &error)) {
        editStatus(error);
        return;
    }
    editApplied();
}

void MxlEditor::removeAreaFromList() {
    const QListWidgetItem* item = areaList_->currentItem();
    if (item == nullptr || !hasDocument()) {
        return;
    }
    const QString name = item->data(Qt::UserRole).toString();
    if (QMessageBox::question(this, QStringLiteral("Удалить область"),
                              QStringLiteral("Удалить область «%1»?").arg(name)) !=
        QMessageBox::Yes) {
        return;
    }
    const std::u16string areaName = name.toStdU16String();
    QString error;
    if (!runEdit(
            QStringLiteral("Удалить область"), 0, -1,
            [areaName](v8::mxl::EditSession& session, std::u16string* message) {
                return session.removeArea(areaName, message);
            },
            &error)) {
        editStatus(error);
        return;
    }
    editApplied();
}

void MxlEditor::selectAreaFromList() {
    const QListWidgetItem* item = areaList_->currentItem();
    if (item == nullptr || !hasDocument()) {
        return;
    }
    const QString name = item->data(Qt::UserRole).toString();
    for (const v8::mxl::NamedArea& area : editDocument().namedAreas) {
        if (toQString(area.name) != name) {
            continue;
        }
        const int left = area.left < 0 ? 0 : area.left;
        const int right = area.right < 0 ? std::max(left, editDocument().maxColumn()) : area.right;
        const int top = area.top < 0 ? 0 : area.top;
        const int bottom =
            area.bottom < 0 ? std::max(top, editDocument().maxRowIndex()) : area.bottom;
        canvas_->selectRange(left, top, right, bottom);
        return;
    }
}

QString MxlEditor::suggestedPath() const {
    if (!filePath_.isEmpty()) {
        return filePath_;
    }
    const QString base = title_.isEmpty() ? QStringLiteral("Макет") : title_;
    return base + QStringLiteral(".mxl");
}

} // namespace v8::mxledit
