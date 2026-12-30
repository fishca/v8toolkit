#pragma once

#include <QHash>
#include <QByteArray>
#include <QPixmap>
#include <QString>
#include <QVariant>

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <QWidget>
#include <QVector>

#include "v8/form/form.h"
#include "object_inspector.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class ObjectInspector;
class QSpinBox;
class QScrollArea;
class QSplitter;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

namespace v8::formui {
class Button;
class MenuPopup;
struct MenuItem;
} // namespace v8::formui

/// Просмотр управляемой формы из базы: дерево элементов, макет, реквизиты,
/// команды и модуль формы.  Отдельный виджет, чтобы окно не знало, как
/// устроена форма: MainWindow читает элемент `<guid>.0` и отдаёт разобранную
/// модель (ADR-0019).
class FormView : public QWidget {
public:
    /// Вид элемента, который можно добавить в форму.  Пока это только виды,
    /// для которых у формы есть писатель (XML-выгрузка или бинарный payload
    /// оболочки); таблица, колонки и служебные панели в список не входят.
    enum class ElementKind {
        Field,
        UsualGroup,
        Button,
        Decoration,
        Pages,
        Page,
    };

    /// Рабочее место формы сам содержит дерево элементов слева вверху:
    /// рядом с ним таблица реквизитов/команд, ниже — предпросмотр на всю
    /// ширину.  Для отдельного вида без общего инспектора дерево и инспектор
    /// становятся двумя страницами его левой панели.
    explicit FormView(QWidget* parent = nullptr,
                      ObjectInspector* sharedInspector = nullptr);

    /// Панель «Элементы формы»: дерево и кнопки добавления/перемещения.
    /// Владелец — FormView: панель уже стоит в его верхней левой части.
    QWidget* structurePanel() const {
        return structurePanel_;
    }
    /// Показывать ли встроенную панель «Элементы формы».  Управляется пунктом
    /// меню «Вид → Структура формы»: у рабочего места она уже не QDockWidget,
    /// поэтому пункт должен скрывать эту колонку, а не открывать пустой док.
    void setStructurePanelVisible(bool visible) {
        if (structurePanel_ != nullptr) {
            structurePanel_->setVisible(visible);
        }
    }
    bool isStructurePanelVisible() const {
        return structurePanel_ != nullptr && !structurePanel_->isHidden();
    }

    /// Выбран ли элемент (в дереве или кликом по макету).  По этому признаку
    /// оболочка показывает правый док свойств: без выделения он только
    /// отнимал бы ширину у формы (ADR-0167).  Строка «Форма» — тоже выбор:
    /// панель показывает свойства и события самой формы (ADR-0196).
    bool hasSelectedItem() const {
        return selectedItem_ != nullptr || formSelected_;
    }
    /// Уведомление о выборе элемента: MainWindow открывает по нему инспектор.
    void setSelectionHandler(std::function<void()> handler) {
        selectionHandler_ = std::move(handler);
    }

    /// Показывает разобранную форму.  `title` — имя вкладки/заголовок,
    /// `elementName` — элемент базы, из которого прочитаны данные.
    void setForm(const v8::form::Form& form, const QString& title, const QString& elementName);

    /// Описание объекта метаданных из базы: двоичная форма хранит вместо
    /// имён реквизитов их UUID, и по этому описанию поля получают подписи
    /// и вид значения.  Перечитывание формы после правки сохраняет описание,
    /// поэтому подписи не пропадают.
    void setObjectInfo(const v8::form::ObjectInfo& info);

    /// Имена элементов стиля конфигурации (GUID → имя): двоичная форма хранит
    /// ссылку на стиль GUID-ом (`style-guid:…`), а раскраска знает только имя
    /// (`style:ИтогиФон`).  Пустая таблица оставляет ссылки как есть.
    void setStyleNames(
        std::vector<std::pair<std::u16string, std::u16string>> names);

    /// Имена типов конфигурации по GUID: определяемый тип (`{"#",guid}`)
    /// раскрывается в `ДенежнаяСумма…`, и поле-итог показывает «0», как в 1С.
    void setTypeNameResolver(std::function<std::u16string(const std::u16string&)> resolver);
    /// Картинка элемента растром: общая картинка конфигурации по ссылке
    /// `CommonPicture.<имя|GUID>`.  Пустая картинка — кнопка и декорация
    /// рисуют значок палитры (ADR-0136).
    void setPictureResolver(std::function<QPixmap(const std::u16string&)> resolver);

    /// Открывает страницу формы по индексу — для снимков и проверки
    /// отрисовки конкретной вкладки без кликов мышью.
    void selectFormPage(int index);
    /// Показывает вкладку «Форма» или «Реквизиты» самого редактора формы.
    void showFormTab();
    void showAttributesTab();
    void showCommandsTab();
    void showModuleTab();
    void showXmlTab();

    /// Поиск по структуре формы: Ctrl+F ставит курсор в поле, Esc/Ctrl+Shift+F
    /// снимают фильтр (как в конструкторе форм).
    void focusStructureSearch();
    void clearStructureFilter();
    /// Задаёт текст фильтра программно (снимки и smoke-прогоны).
    void setStructureFilter(const QString& text);

    /// Снимок всей поверхности формы (без дерева и инспектора).  Нужен для
    /// сравнения с формой 1С: `--form-preview-screenshot` пишет его в файл.
    QPixmap grabPreview() const;

    /// Ширина поверхности формы для замеров.  По умолчанию поверхность
    /// растягивается на видимую область (у 1С форма тоже занимает окно), но
    /// таблица раскладки тогда зависит от ширины панелей конструктора, и две
    /// формы с одним содержимым дают разные числа.  `--form-preview-width`
    /// фиксирует ширину, и сверка с окном 1С идёт на одной поверхности
    /// (ADR-0210).
    void setPreviewWidth(int width);

    /// Рамки контролов превью по элементам формы (TSV: имя, вид, x, y, ширина,
    /// высота в пикселях поверхности).  Раскладка сверяется с окном 1С по
    /// числам, а не на глаз: `--form-preview-dump` пишет эту таблицу в файл.
    QString previewGeometryDump() const;

    /// Модель формы по элементам (TSV: путь, вид, вид группы и поля, видимость,
    /// заголовок, синоним, представление, дети, служебность).  Таблица раскладки
    /// говорит, где элемент встал, а эта — что о нём прочитал разбор: разницу
    /// двух разборов одной формы видно до раскладки (`--form-model-dump`).
    QString formModelDump() const;

    /// Открывает меню командной панели так, как это делает пользователь:
    /// щелчок по кнопке с подписью `label` («Еще», «Печать», группа формы).
    /// `--form-preview-menu` вызывает это перед снимком и таблицей раскладки
    /// (ADR-0212).
    bool openPreviewMenu(const QString& label);
    /// Снимок открытого меню командной панели; пусто — меню не открыто.
    QString previewMenuDump() const;
    QPixmap grabPreviewMenu() const;

    /// Пересобирает превью после смены светлой/тёмной темы: контролы формы
    /// читают палитру при создании.
    void refreshAppearance();

    /// Выбирает элемент формы по имени (для снимков и проверок без мыши).
    bool selectFormItem(const QString& name);

    /// Выбирает строку «Форма» в дереве элементов: панель свойств показывает
    /// саму форму — заголовок, положение командной панели, события формы
    /// (ADR-0196).  В Конфигураторе эта строка тоже выбирается.
    void selectForm();
    bool isFormSelected() const {
        return formSelected_;
    }

    /// Меняет заголовок элемента в модели формы (без записи в XML).
    bool setFormItemTitle(const QString& name, const QString& title);

    /// Сохраняет свойства выбранного элемента в исходный Form.xml.
    bool saveSelectedFormItem();

    /// Для формы, открытой из `.1CD`, пункт «Добавить поле…» должен писать
    /// в бинарный payload, а не в несуществующий Form.xml.  Обработчик
    /// получает имя выбранной группы и вызывается вместо XML-редактора.
    void setAddFieldHandler(std::function<void(const QString&)> handler);
    /// Добавление реквизита формы внешнего объекта: кнопка на вкладке
    /// «Реквизиты» показывает обработчик только тогда, когда запись возможна.
    void setAddAttributeHandler(std::function<void()> handler);
    /// Правка и удаление реквизита на вкладке «Реквизиты» (внешние формы):
    /// обработчики получают имя реквизита формы.
    void setEditAttributeHandler(std::function<void(const QString&)> handler);
    void setRemoveAttributeHandler(
        std::function<bool(const QString&, QString*)> handler);
    /// «Использовать всегда» у колонки реквизита-таблицы значений: обработчик
    /// получает имя реквизита, имя колонки и новое значение.  Без обработчика
    /// галочка остаётся только отображением прочитанного `UseAlways`.
    void setUseAlwaysHandler(
        std::function<bool(const QString& attribute, const QString& column,
                           bool useAlways, QString*)> handler);

    /// То же для кнопки «Группа…»: у формы из базы группа пишется в её
    /// бинарный payload тем же писателем, что у справочника (ADR-0067).
    void setAddGroupHandler(std::function<void(const QString&)> handler);

    /// Кнопка формы из базы: платформа хранит её вместе с собственной
    /// командой формы, поэтому диалог спрашивает имя команды и обработчика,
    /// а заполненный запрос уходит в MainWindow — писателю бинарного payload
    /// (ADR-0177).
    struct NewButton {
        /// Имя кнопки; оно же основа имени команды и подсказки.
        QString name;
        QString title;
        /// Пусто — `<имя>Команда`.
        QString command;
        /// Пусто — имя команды.
        QString action;
        /// Пусто — командная панель формы; иначе группа, страница или группа
        /// кнопок, в которую положить кнопку (ADR-0180).
        QString container;
    };
    void setAddButtonHandler(std::function<void(const NewButton&)> handler);

    /// Надпись формы из базы: запись декорации снята с платформы 8.3.27, и
    /// контейнер выбирает дерево — группа кладёт надпись внутрь себя, любой
    /// другой элемент оставляет её на верхнем уровне (ADR-0179).
    struct NewDecoration {
        QString name;
        QString title;
        /// Пусто — верхний уровень формы.
        QString container;
    };
    void setAddDecorationHandler(std::function<void(const NewDecoration&)> handler);

    /// Группа страниц формы из базы: запись снята с платформы 8.3.27, вид
    /// группы 3 и блок закладок (ADR-0180).  Контейнер выбирает дерево —
    /// обычная группа или страница кладут страницы внутрь себя.
    struct NewPages {
        QString name;
        QString title;
        /// Пусто — верхний уровень формы.
        QString container;
    };
    void setAddPagesHandler(std::function<void(const NewPages&)> handler);

    /// Страница в выбранную группу страниц; заголовок виден на закладке.
    struct NewPage {
        QString name;
        QString title;
        /// Имя группы страниц, в которую положить страницу.
        QString pages;
    };
    void setAddPageHandler(std::function<void(const NewPage&)> handler);

    /// Виды элементов, доступные для текущего выделения и источника.  Список
    /// показывает диалог «Добавить элемент…» и кнопка над деревом.  Поле,
    /// группа и кнопка требуют выбранного контейнера; надпись, страницы и
    /// страница пишутся только в бинарную форму базы (у XML-выгрузки для них
    /// нет писателей, ADR-0179/0180).
    QList<ElementKind> availableElementKinds() const;
    /// Подпись вида элемента для диалога выбора.
    static QString elementKindLabel(ElementKind kind);
    /// Добавляет элемент выбранного вида, как если бы его выбрали в диалоге.
    /// Недоступный вид возвращает false и ничего не пишет.
    bool addElementOfKind(ElementKind kind);
    /// Открывает диалог выбора вида элемента.
    void openAddElementPicker();

    /// История правок формы по снимкам источника.  Для XML-выгрузки снимок —
    /// байты Form.xml и читается самой FormView; для внешней формы оболочка
    /// задаёт чтение/восстановление файла .epf/.erf.  Снимок точный, поэтому
    /// отмена возвращает и байты, которые модель не разбирает (round-trip).
    void setHistoryHandlers(std::function<bool(QByteArray*, QString*)> read,
                            std::function<bool(const QByteArray&, QString*)> restore);
    void setHistoryChangedHandler(std::function<void()> handler);
    bool canUndo() const;
    bool canRedo() const;
    /// Открыта ли сейчас вкладка «Модуль»: там Ctrl+Z принадлежит редактору
    /// текста, а не истории правок формы.
    bool isModuleTabCurrent() const;
    bool undo();
    bool redo();
    void clearHistory();
    QString historyError() const {
        return historyError_;
    }

    /// Команды формы: добавление, правка (имя, синоним, обработчик) и удаление
    /// из вкладки «Команды».  Кнопка, двойной клик и контекстное меню активны
    /// только у внешней формы, где оболочка дала эти обработчики.
    void setAddCommandHandler(std::function<void()> handler);
    void setEditCommandHandler(std::function<void(const QString&)> handler);
    void setRemoveCommandHandler(std::function<bool(const QString&, QString*)> handler);

    /// Модуль внешней формы правится прямо во вкладке «Модуль»: обработчик
    /// получает текст и пишет его через writeExternalFormModule.
    void setSaveModuleHandler(std::function<bool(const QString&, QString*)> handler);
    void setModuleModifiedHandler(std::function<void(bool)> handler);
    /// Внешняя форма (.epf/.erf): модуль, реквизиты и команды доступны правке.
    /// Для формы из базы и XML-выгрузки поведение остаётся прежним.
    void setExternalEditing(bool editable);
    bool isExternalEditing() const {
        return externalEditing_;
    }
    /// Имя формы в составе внешнего объекта (не заголовок вкладки).
    void setFormName(const QString& name) {
        formName_ = name;
    }
    QString formName() const {
        return formName_;
    }
    QString formTitle() const {
        return title_;
    }
    QString selectedItemName() const;
    QString moduleEditorText() const;
    bool isModuleModified() const;
    /// Сохраняет модуль формы обработчиком оболочки; false — ошибка/отмена.
    bool saveModuleEditor();

    /// Удаление и порядок элемента формы из базы.  Обработчик получает имя
    /// элемента и возвращает false с текстом ошибки; открытую вкладку после
    /// правки перечитывает MainWindow, поэтому элемент передаётся именем, а
    /// не ссылкой в разобранной модели.
    void setRemoveItemHandler(std::function<bool(const QString&, QString*)> handler);
    void setMoveItemHandler(
        std::function<bool(const QString&, int offset, QString*)> handler);
    /// Перенос поля внешней формы в выбранную группу/страницу, на верхний
    /// уровень или на соседнее место среди полей своей группы.  Обработчики
    /// получают имя поля и группы (пустая группа у возврата снимает проверку
    /// контейнера) и возвращают false с текстом ошибки.
    void setMoveFieldToGroupHandler(
        std::function<bool(const QString& field, const QString& group, QString*)> handler);
    void setMoveFieldOutOfGroupHandler(
        std::function<bool(const QString& field, const QString& group, QString*)> handler);
    void setMoveFieldInGroupHandler(
        std::function<bool(const QString& field, const QString& group, bool up,
                           QString*)> handler);

    /// Сохранение изменённых свойств выбранного элемента в бинарную форму
    /// базы.  Обработчик вызывается кнопкой инспектора; он получает копию
    /// элемента, чтобы MainWindow мог сформировать update-запрос, и признак
    /// «набор обработчиков изменён»: без него сохранение заголовка
    /// перезаписывало бы и записи событий (ADR-0195).
    void setSaveItemHandler(
        std::function<bool(const v8::form::Item&, bool eventsChanged, QString*)> handler);

    /// Сохранение изменённых свойств заголовка формы и/или событий формы в
    /// двоичную форму базы.  Обработчик получает копию формы и признаки «что
    /// изменилось»: правка заголовка и набор событий пишутся одной стадией и
    /// одним применением конфигурации (ADR-0197).
    void setSaveFormSettingsHandler(
        std::function<bool(const v8::form::Form& form, bool headerChanged,
                           bool eventsChanged, QString*)> handler);

    /// Общий инспектор, живущий в док-окне MainWindow: обновить его по
    /// текущему выбранному элементу, применить свойство или сохранить.
    void refreshInspector();
    void applyExternalInspectorProperty(const QString& key, const QVariant& value);
    /// Правка обработчика события из общего инспектора (вкладка «События»).
    void applyExternalInspectorEvent(const QString& name, const QString& handler);
    bool saveExternalInspector();
    void revertExternalInspector();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class HistoryGuard;
    bool historyAvailable() const;
    bool captureHistorySnapshot(QByteArray* bytes);
    bool restoreHistorySnapshot(const QByteArray& bytes, QString* error);
    void pushHistoryState(const QByteArray& before);
    void updateHistoryUi();
    void fillTree();
    void fillPreview();
    void fillAttributes();
    void fillCommands();
    void fillModule();
    void fillXml();
    void updateModuleDirtyUi(bool dirty);
    void updateAttributeButtons();
    QString selectedAttributeName() const;
    bool selectedAttributeIsMain() const;
    bool selectedAttributeIsColumn() const;
    void applyAttributeUseAlways(const QString& attribute, const QString& column,
                                 bool useAlways);
    QString selectedCommandName() const;
    void editSelectedAttribute();
    void removeSelectedAttribute();
    void showAttributesMenu(const QPoint& position);
    void editCommand(const QString& name);
    void removeCommand(const QString& name);
    void showCommandsMenu(const QPoint& position);
    void addTreeItem(QTreeWidgetItem* parent, const v8::form::Item& item);
    void registerWidget(const v8::form::Item& item, QWidget* widget);
    void selectItem(const v8::form::Item* item);
    void updateInspector(const v8::form::Item* item);
    /// Панель свойств для строки «Форма»: свойства заголовка и события формы
    /// (ADR-0196).
    void updateFormInspector();
    /// Список событий элемента для вкладки «События»: назначенные обработчики
    /// и измеренные события вида, которым обработчик ещё не задан (ADR-0195).
    QVector<ObjectInspectorEvent> inspectorEvents(const v8::form::Item& item) const;
    /// То же для самой формы: 32 измеренных события и назначенные обработчики
    /// (ADR-0196).
    QVector<ObjectInspectorEvent> inspectorFormEvents() const;
    void applyInspectorProperty(const QString& key, const QVariant& value);
    /// Правка свойства заголовка формы: заголовок, автозаголовок, положение
    /// командной панели и вертикальная прокрутка (ADR-0197).
    void applyFormInspectorProperty(const QString& key, const QVariant& value);
    void applyEventHandler(const QString& name, const QString& handler);
    /// Изменились ли обработчики событий выбранного элемента по сравнению с
    /// прочитанной формой: набор пишется только тогда (ADR-0195).
    bool selectedEventsChanged() const;
    /// Изменились ли свойства заголовка формы по сравнению с прочитанной:
    /// неизменённый заголовок не переписывается (ADR-0197).
    bool formHeaderChanged() const;
    /// Запись свойств заголовка формы и событий в источник: `Form.xml` выгрузки
    /// или двоичную форму базы через обработчик оболочки (ADR-0197).
    bool saveFormSettingsToSource();
    void refreshTreeItem(const v8::form::Item& item);
    void revertInspector();
    bool saveInspectorToXml();
    void addFieldToForm();
    void addGroupToForm();
    void addButtonToForm();
    void addDecorationToForm();
    void addPagesToForm();
    void addPageToForm();
    bool canAddElement(ElementKind kind) const;
    void updateAddElementUi();
    /// Drag-and-drop полей в дереве: проверка цели и вызов писателя после
    /// отпускания.  `edge`: -1 — выше строки, 0 — на строку, 1 — ниже.
    bool canDragStructureItem(const QString& fieldName) const;
    bool canDropStructureField(const QString& fieldName, const QString& targetName,
                               bool targetRoot, bool targetGroup, int edge) const;
    void dropStructureField(const QString& fieldName, const QString& targetName,
                            bool targetRoot, bool targetGroup, int edge);
    void removeSelectedItem();
    void moveSelectedItem(int offset);
    void moveSelectedFieldToGroup();
    void moveSelectedFieldOutOfGroup();
    void moveSelectedFieldInGroup(bool up);
    /// Ближайший родительский элемент в дереве формы (для поля — его группа).
    const v8::form::Item* parentGroupOf(const v8::form::Item* item) const;
    /// Правка элемента формы из дерева: контекстное меню правой кнопкой,
    /// Del — удалить, F2 — свойства, Ctrl+Up/Down — порядок.
    void showStructureMenu(const QPoint& position);
    void editSelectedProperties();
    void applyStructureFilter(const QString& text);
    bool selectFirstVisibleItem();
    bool reloadFromXml(const QString& selectName = QString());
    void highlightWidget(QWidget* widget);
    void clearHighlight();
    void addItemsToLayout(QVBoxLayout* layout, const std::vector<v8::form::Item>& items,
                          bool inset = false);
    /// Раскладывает дочерние элементы группы в `body` по правилам 1С:
    /// горизонтальный ряд, сетка `ColumnsCount` или вертикальный стек с
    /// растяжениями (см. formui/form_layout.h).  Возвращает true, если в
    /// макет попал хотя бы один элемент.
    bool layoutGroupChildren(const v8::form::Item& item, QVBoxLayout* body);
    /// Ширина колонки подписей для контейнера: максимум по подписям полей,
    /// которые раскладываются в этом контейнере по вертикали.  Вложенная
    /// вертикальная группа считает свою колонку сама, страницы — тоже.
    /// Горизонтальный ряд наследует колонку родителя, поэтому подписи
    /// «Номер:» и «от:» стоят на одной вертикали с соседними строками.
    /// У горизонтальной группы в колонку входит только её первая колонка:
    /// «Комментарий» страницы выравнивается по полям шапки, а не по подписям
    /// правой колонки (у клиента поле 352 при шапке 352, ADR-0154).
    int captionColumnWidth(const std::vector<v8::form::Item>& items) const;
    /// Ширина подписи поля в пикселях: метрики строки с двоеточием.
    int captionAdvance(const v8::form::Item& item) const;
    /// Стоит ли подпись поля в колонке контейнера (слева от поля).
    bool usesColumnCaption(const v8::form::Item& item) const;
    /// Надпись значения: `<LabelField>` без подписи и синонима с
    /// `<TitleLocation>None</TitleLocation>` — платформа выводит в ней значение
    /// реквизита («ТекущаяВалюта» подвала), а не текст.  Ширину такой надписи
    /// задаёт объявленный `Width`, нижнего предела читаемого поля у неё нет.
    bool isValueLabel(const v8::form::Item& item) const;
    /// Вид значения поля с учётом реквизитов формы — как в buildFieldWidget.
    v8::form::ValueKind fieldValueKind(const v8::form::Item& item) const;
    /// Реквизит формы по пути данных: `Имя` — сам реквизит, `Имя.Колонка` —
    /// колонка таблицы значений (путь объекта `Объект.Реквизит` ищется по
    /// последнему отрезку).
    const v8::form::Attribute* formAttributeAt(const v8::form::Item& item) const;
    /// Вид значения, объявленный самой формой: реквизит формы или его колонка.
    /// Модель формы сравнивается между разборами по этому виду: вид из
    /// метаданных объекта в выгрузке формы отсутствует, и выгрузка его не
    /// знает (ADR-0230).
    v8::form::ValueKind formAttributeValueKind(const v8::form::Item& item) const;
    /// Многострочное ли поле: `<MultiLine>` формы или реквизита и не
    /// выключенное полевым `<TextEdit>false</TextEdit>`.
    bool fieldMultiLine(const v8::form::Item& item) const;
    /// Многострочный редактор по виду значения и свойству поля: неограниченная
    /// строка правится многострочно, если у поля не выключен `<TextEdit>`.
    bool fieldUsesTextEdit(const v8::form::Item& item) const;
    /// Поле даты с кнопкой календаря: её ширина в 1С в объявленную не входит.
    bool isDateField(const v8::form::Item& item) const;
    /// Ширина редактора по объявленным размерам формы, px: `Width`/`MaxWidth`
    /// или типовая ширина по виду значения.  Без ужатия контейнера.
    int preferredEditorWidth(const v8::form::Item& item) const;
    /// Ширина всего контрола поля по содержимому: редактор и кнопка
    /// «перейти».  У 1С объявленная ширина поля — это весь контрол, поэтому
    /// у «Организации» 259 px вместе с кнопкой (ADR-0154).
    int preferredFieldWidth(const v8::form::Item& item) const;
    /// Ширина элемента по содержимому без ужатия: поле, ряд (`captionLabel` —
    /// колонка подписей родителя) или столбец.
    int preferredItemWidth(const v8::form::Item& item, int captionLabel) const;
    /// Ширина вертикального контейнера по содержимому.
    int preferredColumnWidth(const std::vector<v8::form::Item>& items) const;
    /// Ширина горизонтального ряда по содержимому.
    int preferredRowWidth(const std::vector<v8::form::Item>& items, int captionLabel) const;
    /// Предел ужатия элемента: колонка подписей и минимальное поле.
    int minimumItemWidth(const v8::form::Item& item, int captionLabel) const;
    /// Зазор ряда: 6 px между колонками-группами, 8 px между полями ряда.
    int rowSpacing(const std::vector<v8::form::Item>& items) const;
    /// Ширина поля, которую оно получит в контейнере: объявленная, урезанная
    /// остатком полосы значений (`editorBudget_`).
    int fieldWidth(const v8::form::Item& item) const;
    /// Применяет к готовому виджету явные размеры и растяжение элемента.
    void applyItemGeometry(QWidget* widget, const v8::form::Item& item);
    QWidget* buildItemWidget(const v8::form::Item& item);
    /// Построение контрола без применения шрифта элемента: шрифт ставит
    /// `buildItemWidget` после того, как виджет готов (ADR-0135).
    QWidget* buildItemWidgetBody(const v8::form::Item& item);
    QWidget* buildGroupWidget(const v8::form::Item& item);
    /// Группа с `Behavior=PopUp`: подпись-ссылка («Итого»), по нажатию
    /// раскрывающая содержимое во всплывающей панели, как таблица итогов 1С.
    QWidget* buildPopupGroupWidget(const v8::form::Item& item);
    QWidget* buildCommandBarWidget(const v8::form::Item& item,
                                   const v8::form::Item* table = nullptr);
    /// Меню кнопки командной панели: пункты строятся в момент щелчка, потому
    /// что состав «Еще» зависит от ширины панели, а переполнение считается при
    /// каждой раскладке (ADR-0150, ADR-0212).
    void showCommandBarMenu(v8::formui::Button* anchor, std::vector<v8::formui::MenuItem> items);
    QWidget* buildFieldWidget(const v8::form::Item& item);
    QWidget* buildButtonWidget(const v8::form::Item& item);
    QWidget* buildTableWidget(const v8::form::Item& item);
    /// Командная панель таблицы: в форме она лежит дочерним узлом таблицы, а
    /// 1С рисует её полосой над шапкой.  `nullptr` — панели нет или в ней нет
    /// ни одной кнопки.
    QWidget* buildTableCommandBarWidget(const v8::form::Item& item);
    /// Пиктограмма элемента: растровая картинка конфигурации, если её отдал
    /// источник; пусто — вызывающий рисует значок палитры.
    QPixmap itemPicture(const v8::form::Item& item) const;
    /// Пиктограмма по ссылке (`CommonPicture.СостояниеПроверкиКонтрагента`):
    /// картинка шапки колонки выбирается ссылкой `<HeaderPicture>`, а не
    /// полем `picture` элемента.
    QPixmap pictureFor(const std::u16string& reference) const;

    QWidget* buildDecorationWidget(const v8::form::Item& item);

    v8::form::Form form_;
    /// Снимок формы на момент открытия — для «Отменить изменения» в
    /// бинарной форме, где исходный файл недоступен.
    v8::form::Form savedForm_;
    /// Описание объекта для формы из базы: UUID реквизитов → подписи.
    v8::form::ObjectInfo objectInfo_;
    /// Имена элементов стиля конфигурации: GUID → имя (style-guid → style:имя).
    std::vector<std::pair<std::u16string, std::u16string>> styleNames_;
    /// Источник растровых картинок формы; `nullptr` — только значки палитры.
    std::function<QPixmap(const std::u16string&)> pictureResolver_;
    /// Имя типа конфигурации по GUID: определяемый тип → «ДенежнаяСумма…».
    std::function<std::u16string(const std::u16string&)> typeNameResolver_;
    QString title_;
    QString elementName_;
    QLabel* hint_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    /// Вкладки реквизитов и команд над предпросмотром: в рабочем месте 1С
    /// они видны одновременно с деревом и формой, а не вместо неё.
    QTabWidget* dataTabs_ = nullptr;
    QWidget* formPage_ = nullptr;
    QWidget* modulePage_ = nullptr;
    QWidget* xmlPage_ = nullptr;
    QLabel* xmlHint_ = nullptr;
    QPlainTextEdit* xmlView_ = nullptr;
    QTabWidget* leftTabs_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QWidget* previewPanel_ = nullptr;
    QWidget* selectionOverlay_ = nullptr;
    QHash<quintptr, QWidget*> widgets_;
    QHash<quintptr, QTreeWidgetItem*> treeNodes_;
    v8::form::Item* selectedItem_ = nullptr;
    /// Выбрана строка «Форма»: у неё нет `Item`, панель показывает заголовок
    /// и события самой формы (ADR-0196).
    bool formSelected_ = false;
    QLabel* inspectorName_ = nullptr;
    QLabel* inspectorKind_ = nullptr;
    QLineEdit* titleEdit_ = nullptr;
    QCheckBox* visibleCheck_ = nullptr;
    QSpinBox* widthSpin_ = nullptr;
    QSpinBox* heightSpin_ = nullptr;
    QWidget* inspector_ = nullptr;
    ObjectInspector* objectInspector_ = nullptr;
    QPushButton* saveXmlButton_ = nullptr;
    QPushButton* addAttributeButton_ = nullptr;
    QPushButton* editAttributeButton_ = nullptr;
    QPushButton* removeAttributeButton_ = nullptr;
    QPushButton* addCommandButton_ = nullptr;
    QPushButton* saveModuleButton_ = nullptr;
    QPushButton* addElementButton_ = nullptr;
    QLabel* moduleHint_ = nullptr;
    /// Внешняя форма: вкладки «Реквизиты», «Команды» и «Модуль» правятся.
    bool externalEditing_ = false;
    QString formName_;
    std::function<void()> addAttributeHandler_;
    std::function<void(const QString&)> editAttributeHandler_;
    std::function<bool(const QString&, QString*)> removeAttributeHandler_;
    std::function<bool(const QString&, const QString&, bool, QString*)> useAlwaysHandler_;
    std::function<void()> addCommandHandler_;
    std::function<void(const QString&)> editCommandHandler_;
    std::function<bool(const QString&, QString*)> removeCommandHandler_;
    std::function<bool(const QString&, QString*)> saveModuleHandler_;
    std::function<void(bool)> moduleModifiedHandler_;
    std::function<void(const QString&)> addFieldHandler_;
    std::function<void(const QString&)> addGroupHandler_;
    std::function<void(const NewButton&)> addButtonHandler_;
    std::function<void(const NewDecoration&)> addDecorationHandler_;
    std::function<void(const NewPages&)> addPagesHandler_;
    std::function<void(const NewPage&)> addPageHandler_;
    std::function<bool(const QString&, QString*)> removeItemHandler_;
    std::function<bool(const QString&, int, QString*)> moveItemHandler_;
    std::function<bool(const QString&, const QString&, QString*)> moveFieldToGroupHandler_;
    std::function<bool(const QString&, const QString&, QString*)> moveFieldOutOfGroupHandler_;
    std::function<bool(const QString&, const QString&, bool, QString*)>
        moveFieldInGroupHandler_;
    std::function<bool(const v8::form::Item&, bool eventsChanged, QString*)> saveItemHandler_;
    std::function<bool(const v8::form::Form& form, bool headerChanged,
                       bool eventsChanged, QString*)>
        saveFormSettingsHandler_;
    QSplitter* designSplitter_ = nullptr;
    QScrollArea* previewArea_ = nullptr;
    QWidget* previewContent_ = nullptr;
    QVBoxLayout* previewLayout_ = nullptr;
    /// Кнопки командных панелей, у которых есть меню, и открытое меню.  Пункты
    /// строятся по щелчку: состав «Еще» зависит от ширины панели (ADR-0212).
    std::vector<v8::formui::Button*> previewMenuButtons_;
    v8::formui::MenuPopup* previewMenu_ = nullptr;
    /// Ширина поверхности для замеров (`--form-preview-width`); 0 — поверхность
    /// растягивается на видимую область, как окно клиента (ADR-0210).
    int previewFixedWidth_ = 0;
    QTreeWidget* attributes_ = nullptr;
    QTableWidget* commands_ = nullptr;
    QTabWidget* formPages_ = nullptr;
    /// Текущая колонка подписей контейнера, который раскладывается сейчас.
    /// Горизонтальные ряды читают её у родителя; вертикальные контейнеры
    /// пересчитывают её по своим полям (см. captionColumnWidth).
    int captionWidth_ = 0;
    /// Ширина содержимого контейнера, который раскладывается сейчас, px; 0 —
    /// ширина не ограничена (галерея, всплывающая группа).  Страница берёт её
    /// из формы (`kPageContentWidth`), колонка — из ужатия ряда (ADR-0154).
    int contentWidth_ = 0;
    /// Сколько пикселей полоса значений контейнера оставила полю: редактор не
    /// шире этого значения, а 0 — ширина по объявленным размерам формы.
    int editorBudget_ = 0;
    /// DataPath переключателей, уже отмеченных в этой пересборке превью.
    /// У платформы несколько `RadioButtonField` с общим DataPath — одна
    /// группа: значение реквизита одно, и отмечена в ней одна кнопка.  Без
    /// этого «НесколькоВалют» (две кнопки на одном реквизите) показывал две
    /// отмеченные сразу (ADR-0151).
    std::set<std::u16string> checkedRadioPaths_;
    int activePage_ = 0;
    QPlainTextEdit* module_ = nullptr;
    /// Левая панель «Элементы»; в док-режиме её забирает MainWindow.
    QWidget* structurePanel_ = nullptr;
    /// Поиск по дереву элементов формы: фильтр не должен теряться при
    /// перечитывании формы после правки, поэтому текст хранится здесь.
    QLineEdit* structureFilter_ = nullptr;
    /// Реакция оболочки на выбор элемента (показ инспектора).
    std::function<void()> selectionHandler_;
    /// Снимки до и после правок; верхний — ближайший к текущему состоянию.
    std::vector<QByteArray> undoHistory_;
    std::vector<QByteArray> redoHistory_;
    std::function<bool(QByteArray*, QString*)> historyRead_;
    std::function<bool(const QByteArray&, QString*)> historyRestore_;
    std::function<void()> historyChangedHandler_;
    QString historyError_;
    QString historySourceKey_;
    bool historyInitialized_ = false;
    bool fillingModule_ = false;
    /// Развёрнутые реквизиты-таблицы: переживают перечитывание той же формы
    /// после правки.  Ключ — имя реквизита формы.
    std::set<QString> expandedAttributeColumns_;
};
