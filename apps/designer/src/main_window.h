#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QHash>
#include <QMainWindow>
#include <QPixmap>
#include <QString>

#include "catalog_create.h"
#include "catalog_edit.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/config_writer.h"
#include "v8/metadata/object_kinds.h"

class QAction;
class QCloseEvent;
class QDockWidget;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QPoint;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace v8::form {
struct Form;
struct Item;
struct ObjectInfo;
}

namespace v8::mxledit {
class MxlEditor;
}

/// Макет из базы, открытый на правку: что и куда записывать при сохранении.
/// Общий макет — самостоятельный объект (`CommonTemplate`); макет объекта
/// живёт в коллекции `Templates` описателя документа, отчёта или обработки
/// (ADR-0172).
struct BaseTemplateRef {
    std::u16string kind;      ///< `CommonTemplate`, `Document`, `Report`, `DataProcessor`
    std::u16string ownerName; ///< имя объекта-владельца; у общего макета пусто
    std::u16string name;      ///< имя макета
    bool common = false;
    /// Макет внешнего объекта (.epf/.erf): пишется обратно в контейнер, а не
    /// в таблицы CONFIG/CONFIGSAVE файловой базы.
    bool external = false;

    bool valid() const {
        return common || !kind.empty();
    }
};

class FormDesigner;
class FormInspector;
class FormView;
class ObjectInspector;
class ObjectPalette;
class DocumentArea;

class MainWindow : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);
    /// Гасит сигналы рабочей области и доков на время разрушения окна: при
    /// уничтожении дочерних окон MDI шлёт `currentChanged(-1)`, а обработчики
    /// ходят в уже разрушенные поля `MainWindow` (ADR-0167).
    ~MainWindow() override;

    /// Opens a configuration container or a file infobase.  Returns false and
    /// shows a message when the file cannot be read.
    bool openFile(const QString& path);

    /// Selects the metadata object whose name matches `text` (exact name first,
    /// then the first name that contains it) and shows its palette, the way a
    /// click would.  Used by `--select` so screenshots and smoke runs can open a
    /// known object (ADR-0018).
    bool selectTreeNode(const QString& text);

    /// Активирует текущий узел дерева тем же обработчиком, что и двойной клик
    /// или Enter (`activateCfObject`).  Нужен `--activate-selected`: без него
    /// открытие модуля или тела объекта из дерева нечем проверить без мыши.
    bool activateSelectedTreeNode();

    /// Opens a form of a metadata object by names, e.g.
    /// ("Контролы", "ПоляВвода") from `--open-form`.  Used for screenshots and
    /// smoke runs, so the form tab is opened through the same code path as a
    /// double click (ADR-0019).
    bool openFormByName(const QString& objectQuery, const QString& formQuery);
    /// Выбирает элемент в текущей открытой вкладке формы (для снимков и
    /// smoke-проверки Object Inspector).
    bool selectOpenFormItem(const QString& name);
    /// Ставит обработчик события элементу открытой формы тем же путём, что
    /// ввод в панели свойств, и с `save` пишет форму (`--form-event` + 
    /// `--form-save`): smoke-проверка записи событий из конструктора (ADR-0195).
    bool setOpenFormEvent(const QString& item, const QString& event,
                          const QString& handler, bool save);
    /// Правит свойство заголовка открытой формы тем же путём, что ввод в
    /// панели свойств, и с `save` пишет форму (`--form-header` +
    /// `--form-save`): smoke-проверка правки заголовка из конструктора
    /// (ADR-0197).  Поля: «Заголовок», «Автозаголовок», «Командная панель»
    /// (нет/авто/сверху/снизу), «Прокрутка» (авто/использовать/при
    /// необходимости/без растягивания).
    bool setOpenFormHeader(const QString& field, const QString& value, bool save);
    /// Сохраняет открытую форму тем же путём, что кнопка «Сохранить» панели:
    /// пишет изменённые свойства заголовка и события (ADR-0197).
    bool saveOpenForm();
    /// Переключает страницу формы в открытой вкладке (`--form-page`): у форм
    /// из `.1CD` страницы тоже есть, а снимки вкладок нужны для сверки с 1С.
    bool selectOpenFormPage(int index);
    /// Фиксирует ширину поверхности формы (`--form-preview-width`) — для
    /// замеров: иначе поверхность растягивается на видимую область, и таблица
    /// раскладки зависит от ширины панелей конструктора (ADR-0210).
    bool setOpenFormPreviewWidth(int width);
    /// Задаёт фильтр дерева элементов открытой формы (`--form-filter`): тем
    /// же полем, что Ctrl+F, но без ручного ввода — для снимков.
    bool setOpenFormStructureFilter(const QString& text);
    /// Меняет заголовок элемента открытой формы из базы и сохраняет его
    /// обработчиком инспектора (`--form-title` с `--form-save`): smoke-путь
    /// проверяет правку свойств, а не только писатель payload (ADR-0178).
    bool saveOpenFormItemTitle(const QString& name, const QString& title);
    /// Открывает управляемую форму из XML-выгрузки платформы (`Ext/Form.xml`).
    bool openFormXmlFile(const QString& path, int pageIndex = -1,
                         const QString& itemName = QString(),
                         const QString& titleEdit = QString(),
                         bool saveAfter = false);
    /// Открывает платформенную XML-выгрузку табличного документа
    /// (`Ext/Template.xml`, `--open-template-xml`) в просмотре макета; модель
    /// собирается из XML (P6, §7.3 плана), запись в файл или базу не ведётся.
    bool openTemplateXmlFile(const QString& path);

    /// Снимок поверхности открытой формы без дерева, инспектора и закладок
    /// окна.  `--form-preview-screenshot` пишет его в файл — так превью
    /// сравнивается с экраном формы в 1С.
    QPixmap grabOpenFormPreview() const;
    /// Таблица рамок контролов поверхности формы (TSV).  `--form-preview-dump`
    /// пишет её в файл: геометрия сверяется с окном 1С по числам.
    QString dumpOpenFormPreviewGeometry() const;

    /// Модель открытой формы (TSV: путь, вид, флаги, заголовок, синоним,
    /// путь данных) — `--form-model-dump`.  По ней сверяются два разбора одной
    /// формы: таблица раскладки показывает следствие, эта — причину.
    QString dumpOpenFormModel() const;

    /// Меню командной панели открытой формы: щелчок по кнопке с подписью
    /// `label` (`--form-preview-menu`), снимок меню и таблица его строк —
    /// `--form-preview-menu-shot` и `--form-preview-menu-dump` (ADR-0212).
    bool openFormPreviewMenu(const QString& label);
    QPixmap grabOpenFormPreviewMenu() const;
    QString dumpOpenFormPreviewMenu() const;
    /// Картинка элемента формы растром по ссылке `CommonPicture.<имя|GUID>`:
    /// payload общей картинки из базы или файл `Ext/Picture` из выгрузки.
    /// Пустая картинка — рендерер рисует значок палитры (ADR-0136).
    QPixmap formPicturePixmap(const std::u16string& reference);

    /// Opens a template of a metadata object by names (`--open-template`).
    bool openTemplateByName(const QString& objectQuery, const QString& templateQuery);

    /// Открывает файл макета `.mxl` в редакторе (`--open-mxl`, меню «Файл»).
    /// Возвращает false и пишет причину в «Сообщения», если файл не макет.
    bool openMxlFile(const QString& path);
    /// Новый макет в редакторе (`--new-mxl`, меню «Файл»).
    void newMxlDocument();
    /// Действующий редактор макета (nullptr, если активна другая вкладка).
    v8::mxledit::MxlEditor* currentMxlEditor() const;
    /// Сохраняет действующий макет; false — отмена выбора файла или ошибка.
    bool saveCurrentMxl();
    /// «Сохранить макет как…»: пишет копию в выбранный файл (и, если файл уже
    /// был, оставляет рядом резервную копию `.bak-…`).
    bool saveCurrentMxlAs();
    /// Скриптовое сохранение действующего макета из базы (`--save-template`):
    /// тот же путь записи, что у «Сохранить», но без вопроса о записи.
    bool saveCurrentTemplateToBase();

    /// Открывает вкладку «Элементы управления» с галереей собственных
    /// контролов формы; пункт меню «Вид» и `--gallery` ведут сюда же.
    void openControlGallery();

    /// Открывает пустую форму в конструкторе.  Используется меню и
    /// `--new-form` для smoke-прогонов.
    void newForm();
    /// «Файл → Создать внешнюю обработку…» / «…внешний отчёт…»: спрашивает
    /// путь и свойства, создаёт контейнер и открывает его в окне.
    bool newExternalObject(bool report);
    /// Тот же путь записи без диалогов для `--new-external`: создаёт `.epf`
    /// (`report == false`) или `.erf`, перечитывает дерево и пишет сообщение.
    bool createExternalObjectFile(const QString& path, bool report, const QString& name,
                                  const QString& synonym, const QString& comment,
                                  bool interactive = false);

    /// Создаёт справочник в открытой файловой базе и перестраивает дерево
    /// (ADR-0032).  Диалоги задаёт `interactive`: пункт контекстного меню
    /// ведёт себя разговорчиво, `--add-catalog` — молча, чтобы smoke-прогон
    /// проверял тот же путь записи, но не ждал нажатия кнопки.
    bool createCatalog(const QString& name, bool interactive = false,
                       CatalogCreate::Report* report = nullptr);

    /// Smoke-путь правки модуля: пишет текст из файла в модуль объекта или
    /// менеджера справочника, без вкладки и диалогов (ADR-0040).
    bool saveModuleFile(const QString& object, const QString& kindName, const QString& filePath);
    /// Smoke-путь корневого модуля: `--set-root-module <вид> <файл>`.
    bool setRootModuleFile(const QString& kindName, const QString& filePath);

    /// Добавляет реквизит справочника: диалог, запись в неприменённую
    /// конфигурацию и перечитывание дерева (ADR-0041).
    bool addCatalogAttribute(int categoryIndex, int objectIndex, bool interactive);
    bool addTabularSection(int categoryIndex, int objectIndex, bool interactive);
    /// Правка внешнего объекта (.epf/.erf): свойства, реквизит или табличная
    /// часть пишутся прямо в контейнер (ADR-0235).
    bool editExternalObject(int categoryIndex, int objectIndex, bool interactive);
    bool addExternalAttribute(int categoryIndex, int objectIndex, bool interactive);
    bool addExternalTabularSection(int categoryIndex, int objectIndex, bool interactive);
    bool addExternalForm(int categoryIndex, int objectIndex, bool interactive);
    /// Правка и удаление состава внешнего объекта: те же писатели, что у
    /// `v8tool ext …`, с обычными диалогами и подтверждениями.
    bool editExternalAttribute(int categoryIndex, int objectIndex, int entryIndex,
                               bool interactive);
    bool removeExternalAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                 bool interactive);
    bool editExternalTabularSection(int categoryIndex, int objectIndex, int entryIndex,
                                    bool interactive);
    bool removeExternalTabularSection(int categoryIndex, int objectIndex, int entryIndex,
                                      bool interactive);
    bool editExternalTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                      int childIndex, bool interactive);
    bool removeExternalTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                        int childIndex, bool interactive);
    bool editExternalForm(int categoryIndex, int objectIndex, int entryIndex, bool interactive);
    bool setExternalFormDefault(int categoryIndex, int objectIndex, int entryIndex,
                                bool interactive);
    bool removeExternalForm(int categoryIndex, int objectIndex, int entryIndex,
                            bool interactive);
    /// Свойства существующего макета внешнего объекта: имя, синоним и
    /// комментарий без замены тела.  Открытый редактор MXL получает новое имя,
    /// чтобы сохранение искало макет по актуальному имени.
    bool editExternalTemplate(int categoryIndex, int objectIndex, int entryIndex, bool interactive);
    /// Реквизит ТЧ внешнего объекта: имя ТЧ берётся из выбранного узла.
    bool addExternalTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                     bool interactive);
    /// Реквизит управляемой формы внешнего объекта пишется прямо в payload
    /// формы и перечитывает уже открытую вкладку.
    bool addExternalFormAttribute(const QString& formName);
    /// Правка и удаление реквизита управляемой формы внешнего объекта: те же
    /// пути, что у вкладки «Реквизиты» FormView.  `interactive == false` —
    /// без вопросов подтверждения (smoke-прогоны).
    bool editExternalFormAttribute(const QString& formName, const QString& attributeName,
                                   bool interactive = true);
    bool removeExternalFormAttribute(const QString& formName, const QString& attributeName,
                                     bool interactive = true, QString* error = nullptr);
    /// «Использовать всегда» у колонки реквизита-таблицы значений: пишет
    /// восьмое поле записи реквизита и перечитывает открытые вкладки форм.
    bool setExternalFormAttributeUseAlways(const QString& formName,
                                           const QString& attributeName,
                                           const QString& columnName, bool useAlways,
                                           QString* error = nullptr);
    /// Добавление, правка и удаление команды формы внешнего объекта: имя,
    /// синоним и процедура-обработчик (диалог), удаление — с подтверждением;
    /// команда, на которую ссылается кнопка, не удаляется.
    bool addExternalFormCommand(const QString& formName);
    bool editExternalFormCommand(const QString& formName, const QString& commandName,
                                 bool interactive = true);
    bool removeExternalFormCommand(const QString& formName, const QString& commandName,
                                   bool interactive = true, QString* error = nullptr);
    /// Скриптовый путь правки команды без диалога: те же проверки и запись,
    /// что у `editExternalFormCommand` (smoke-прогон `--form-command-set`).
    bool setExternalFormCommand(const QString& formName, const QString& commandName,
                                const QString& newName, const QString& synonym,
                                const QString& action);
    /// Сохранение текста модуля формы внешнего объекта в файл .epf/.erf.
    bool saveExternalFormModule(const QString& formName, const QString& text,
                                QString* error = nullptr);
    /// Показывает вкладку FormView открытой формы («Форма», «Реквизиты»,
    /// «Команды», «Модуль») — для smoke-снимков.
    bool showOpenFormTab(const QString& tabName);
    /// Табличная часть выводится на форму внешнего объекта таблицей с
    /// колонками (ADR-0238).  Из дерева форма выбирается диалогом, если её
    /// несколько; запись идёт тем же `addExternalFormTable`, что и в CLI.
    bool addExternalTabularSectionToForm(int categoryIndex, int objectIndex, int entryIndex);
    bool addExternalFormTableToForm(const QString& formName, const QString& tabularName);
    /// «Добавить поле…» у открытой формы внешнего объекта: выбирает реквизит
    /// объекта или колонку табличной части и пишет поле с объектным DataPath.
    bool addExternalFormFieldInteractive(const QString& formName);
    /// Макет внешнего объекта: пустой MXL или макет без тела; создаётся тем же
    /// диалогом, что и макет объекта файловой базы.
    void addExternalTemplateFromTree(int categoryIndex, int objectIndex);
    bool removeTabularSection(int categoryIndex, int objectIndex, int sectionIndex,
                              bool interactive);
    bool addTabularSectionAttribute(int categoryIndex, int objectIndex, int sectionIndex,
                                    bool interactive);
    bool editTabularSectionAttribute(int categoryIndex, int objectIndex, int sectionIndex,
                                     int entryIndex, int childIndex, bool interactive);

    /// Правит реквизит из дерева: имя, тип, синоним, комментарий.
    bool editCatalogAttribute(int categoryIndex, int objectIndex, int entryIndex, bool interactive);

    /// Реквизиты документа: диалог, запись и применение без платформы
    /// (ADR-0115).  Документ — вид с физической таблицей, поэтому правка
    /// идёт сразу в применённую конфигурацию.
    bool addDocumentAttribute(int categoryIndex, int objectIndex, bool interactive);
    bool editDocumentAttribute(int categoryIndex, int objectIndex, int entryIndex,
                               bool interactive);
    bool removeDocumentAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                 bool interactive);
    /// Smoke-путь: добавить реквизит документа (`string:20`, `number:10.2`,
    /// `date`, `bool`, `ref:Catalog.Имя`).
    bool addDocumentAttributeByName(const QString& document, const QString& name,
                                    const QString& typeText);
    /// Общая запись реквизита документа: открывает базу, пишет метаданные и
    /// применяет конфигурацию (add — добавить, иначе правка).
    bool writeDocumentAttributeChange(bool add,
                                      const v8::metadata::DocumentAttributeDraft& draft,
                                      const v8::metadata::DocumentAttributeUpdate& update,
                                      QString* message, QString* error);

    /// Табличные части документа (ADR-0116): создание части, добавление,
    /// правка и удаление реквизита строки.  Каждая операция пишет описатель и
    /// применяет конфигурацию сама — платформа не нужна.
    bool addDocumentTabularSection(int categoryIndex, int objectIndex, bool interactive);
    bool removeDocumentTabularSection(int categoryIndex, int objectIndex, int entryIndex,
                                      bool interactive);
    bool addDocumentTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                     bool interactive);
    bool editDocumentTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                      int childIndex, bool interactive);
    bool removeDocumentTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                        int childIndex, bool interactive);
    /// Smoke-путь: создать ТЧ документа (`--add-document-tabular`).
    bool addDocumentTabularByName(const QString& document, const QString& section);
    /// Smoke-путь: создать пустую форму документа (`--add-document-form`).
    bool addDocumentFormByName(const QString& document, const QString& name,
                               const QString& synonym);
    /// Smoke-путь правки элементов формы в базе (`--add-form-field`): поле
    /// ввода в форму справочника или документа, владелец — по имени.
    bool addFormFieldByName(const QString& objectName, const QString& formName,
                            const QString& fieldName, const QString& attribute,
                            const QString& title = QString(),
                            const QString& group = QString());

    /// Smoke-путь кнопки формы (`--form-add-button`): команда и кнопка в
    /// командной панели или в выбранном контейнере тем же писателем, что у
    /// пункта «Добавить кнопку…».
    bool addFormButtonByName(const QString& objectName, const QString& formName,
                             const QString& buttonName, const QString& title,
                             const QString& command, const QString& action,
                             const QString& container = QString());
    /// Группа формы из базы: диалог (имя, заголовок, ориентация) и общий
    /// писатель, которым пользуется и smoke-путь `--form-add-group`.
    bool writeGroupToFormInDatabase(const QString& objectName, const QString& formName,
                                    const QString& name, const QString& title, int orientation,
                                    int behavior, int representation, int showTitle,
                                    int collapsed, QString* error);
    bool addFormGroupByName(const QString& objectName, const QString& formName,
                            const QString& groupName, const QString& title, int orientation);
    /// Smoke-путь удаления и порядка элемента формы (`--form-remove-item`,
    /// `--form-move-item`).
    bool removeFormItemByName(const QString& objectName, const QString& formName,
                              const QString& itemName);
    bool moveFormItemByName(const QString& objectName, const QString& formName,
                            const QString& itemName, bool up);
    /// Smoke-путь надписи формы (`--form-add-decoration`).
    bool addFormDecorationByName(const QString& objectName, const QString& formName,
                                 const QString& name, const QString& title,
                                 const QString& container);
    /// Smoke-путь страниц формы (`--form-add-pages`, `--form-add-page`).
    bool addFormPagesByName(const QString& objectName, const QString& formName,
                            const QString& name, const QString& title,
                            const QString& container);
    bool addFormPageByName(const QString& objectName, const QString& formName,
                           const QString& pages, const QString& name, const QString& title);
    /// Smoke-путь переноса поля на страницу или в группу
    /// (`--form-move-field-group`, ADR-0181).
    bool moveFormFieldToGroupByName(const QString& objectName, const QString& formName,
                                    const QString& field, const QString& group);
    /// Smoke-путь возврата поля на верхний уровень (`--form-move-field-out`) и
    /// перестановки внутри группы (`--form-move-field-in-group`, ADR-0182).
    bool moveFormFieldOutOfGroupByName(const QString& objectName, const QString& formName,
                                       const QString& field, const QString& group);
    bool moveFormFieldInGroupByName(const QString& objectName, const QString& formName,
                                    const QString& group, const QString& field, bool up);

    /// Smoke-путь: создать графу журнала (`--add-journal-column`).
    bool addDocumentJournalColumnByName(const QString& journal, const QString& name,
                                        const QString& references);

    /// Smoke-путь: создать регистр сведений с измерением и ресурсом
    /// (`--add-inforegister`); тип задаётся как `Строка(20)` или `Catalog.Имя`.
    bool addInformationRegisterByName(const QString& name, const QString& dimension,
                                      const QString& resource);

    /// Smoke-путь: создать регистр накопления с документом-регистратором и
    /// ресурсом (`--add-accumregister`); тип — как у поля регистра сведений.
    bool addAccumulationRegisterByName(const QString& name, const QString& recorder,
                                       const QString& resource);

    /// Smoke-путь: создать регистр бухгалтерии с планом счетов, документом-
    /// регистратором, измерением и ресурсом (`--add-accountingregister`).
    bool addAccountingRegisterByName(const QString& name, const QString& chart,
                                     const QString& recorder, const QString& dimension,
                                     const QString& resource);

    /// Графы журнала документов (ADR-0117): диалог, запись и применение без
    /// платформы.  Графа — элемент коллекции `5aee69df-…`, который ссылается на
    /// реквизиты зарегистрированных документов; поле таблицы журнала
    /// перестраивает то же применение.
    bool addDocumentJournalColumn(int categoryIndex, int objectIndex, bool interactive);
    bool editDocumentJournalColumn(int categoryIndex, int objectIndex, int entryIndex,
                                   bool interactive);
    bool removeDocumentJournalColumn(int categoryIndex, int objectIndex, int entryIndex,
                                     bool interactive);

    /// Smoke-путь: добавить реквизит по имени справочника и типу
    /// (`string:20`, `number:10.2`, `date`, `bool`).
    bool addAttributeByName(const QString& catalog, const QString& name, const QString& typeText);
    bool addTabularSectionByName(const QString& catalog, const QString& section);
    /// Создание общего модуля без диалога: smoke-флаг `--add-module`.
    bool addCommonModuleByName(const QString& name);
    /// Свойства общего модуля: имя, синоним, комментарий, флаги.
    bool editCommonModule(int categoryIndex, int objectIndex, bool interactive);
    /// Удаление общего модуля: файлы, список класса и версии.
    bool removeCommonModule(int categoryIndex, int objectIndex, bool interactive);
    /// Параметры сеанса: создание из меню ветки и правка свойств объекта.
    bool addSessionParameterFromTree();
    bool editSessionParameter(int categoryIndex, int objectIndex, bool interactive);
    /// Общие реквизиты: создание из меню ветки и правка свойств.
    bool addCommonAttributeFromTree();
    bool editCommonAttribute(int categoryIndex, int objectIndex, bool interactive);
    bool removeCommonAttribute(int categoryIndex, int objectIndex, bool interactive);
    bool addFilterCriterionFromTree();
    bool editFilterCriterion(int categoryIndex, int objectIndex, bool interactive);
    bool removeFilterCriterion(int categoryIndex, int objectIndex, bool interactive);
    bool addEventSubscriptionFromTree();
    bool editEventSubscription(int categoryIndex, int objectIndex, bool interactive);
    bool removeEventSubscription(int categoryIndex, int objectIndex, bool interactive);
    bool addScheduledJobFromTree();
    bool editScheduledJob(int categoryIndex, int objectIndex, bool interactive);
    bool removeScheduledJob(int categoryIndex, int objectIndex, bool interactive);
    /// Общий движок видов (ADR-0103): создание из меню ветки, правка свойств и
    /// удаление объекта любого вида, описанного в `objectKinds()`.
    bool addObjectKindFromTree(const std::u16string& kindId);
    bool editGenericObject(int categoryIndex, int objectIndex, bool interactive);
    bool removeGenericObject(int categoryIndex, int objectIndex, bool interactive);
    /// Пишет новый объект общего вида без диалога: общий путь для меню и
    /// smoke-флага `--add-object-kind`.
    bool createObjectKind(const v8::metadata::ObjectDraft& draft);
    /// Smoke-путь: добавить объект общего вида по имени вида.
    bool addObjectKindByName(const QString& kind, const QString& name);
    bool addExchangePlanFromTree();
    bool editExchangePlan(int categoryIndex, int objectIndex, bool interactive);
    bool removeExchangePlan(int categoryIndex, int objectIndex, bool interactive);
    bool addExchangePlanAttribute(int categoryIndex, int objectIndex, bool interactive);
    bool editExchangePlanAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                   bool interactive);
    bool removeExchangePlanAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                     bool interactive);
    bool addExchangePlanTabularSection(int categoryIndex, int objectIndex, bool interactive);
    bool addExchangePlanTabularAttribute(int categoryIndex, int objectIndex, int sectionIndex,
                                         bool interactive);
    bool removeExchangePlanTabularSection(int categoryIndex, int objectIndex, int sectionIndex,
                                          bool interactive);
    bool removeExchangePlanTabularAttribute(int categoryIndex, int objectIndex, int sectionIndex,
                                            int entryIndex, bool interactive);
    bool addExchangePlanCommand(int categoryIndex, int objectIndex, bool interactive);
    bool editExchangePlanCommand(int categoryIndex, int objectIndex, int entryIndex,
                                 bool interactive);
    bool removeExchangePlanCommand(int categoryIndex, int objectIndex, int entryIndex,
                                   bool interactive);
    /// Создание без диалога для smoke: `--add-session-param <имя> <тип>`.
    bool addSessionParameterByName(const QString& name, const QString& typeSpec);
    bool removeTabularSectionByName(const QString& catalog, const QString& section);
    bool addTabularSectionAttributeByName(const QString& catalog, const QString& section,
                                          const QString& name, const QString& typeText);

    /// Smoke-путь обновления конфигурации: применить неприменённое без диалогов.
    bool applyStagedConfiguration(QString* error);

    /// Общий путь записи реквизита: база, писатель, перечитывание дерева.
    bool writeAttributeChange(bool add, const QString& catalog,
                              const v8::metadata::CatalogAttributeDraft& draft,
                              const v8::metadata::CatalogAttributeUpdate& update, QString* message,
                              QString* error);

    /// Применяет неприменённую конфигурацию штатным обновлением 1С
    /// (`DESIGNER /UpdateDBCfg`): только платформа умеет перестраивать таблицы
    /// (ADR-0042).  Возвращает false, если 1С не найдена или обновление упало.
    bool updateDatabaseConfiguration(QString* error);
    bool quietUpdates_ = false;
    /// Запуск платформы 1С в одном из клиентских режимов: конфигуратор,
    /// тонкий или толстый клиент.  База берётся из уже открытого `cfPath_`.
    enum class PlatformLaunch { Configurator, ThinClient, ThickClient };
    void launchPlatform(PlatformLaunch mode);
    /// Пробует применить неприменённую конфигурацию сами, без 1С (ADR-0043).
    bool applyDatabaseNatively(QString* error);
    /// Smoke-прогонам диалоги не нужны: они не должны ждать ответа.
    void setQuietUpdates(bool quiet) { quietUpdates_ = quiet; }

    /// Есть ли в базе сохранённая, но не применённая конфигурация.
    bool hasStagedConfiguration() const;

    /// Включает или выключает «Обновить БД» по состоянию CONFIGSAVE.
    void refreshUpdateAvailability();

    /// Открывает вкладку модуля справочника по имени объекта; путь для
    /// smoke-прогонов и снимков: вкладка та же, что открывает меню.
    bool openModuleByName(const QString& object, const QString& kindName);

    /// Правка справочника из контекстного меню: диалог с именем, синонимом и
    /// комментарием, запись в базу и перестроение дерева (ADR-0038).
    bool editCatalog(int categoryIndex, int objectIndex, bool interactive);

    /// Переименование без диалога — путь для smoke-прогонов
    /// (`--rename-catalog <было>=<стало>`): тот же писатель и то же
    /// обновление дерева, что у пункта меню.
    bool renameCatalog(const QString& from, const QString& to);

    /// Выделяет элемент конструктора по имени; используется снимками и
    /// smoke-прогонами, чтобы показать инспектор конкретного поля.
    bool selectDesignerElement(const QString& name);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    /// Общая часть правки справочника: закрыть Reader, записать, открыть базу
    /// заново, показать дерево и сообщения.  Возвращает результат записи.
    bool applyCatalogEdit(const CatalogEdit::Request& request, const QString& title,
                          bool interactive);

    /// Куда сообщать об ошибке открытия: диалог — для выбора файла мышью,
    /// панель «Сообщения» — для аргумента командной строки, где модальное окно
    /// недопустимо.
    enum class FailureReport { Dialog, Output };

    void buildMenu();
    /// Подменю «Сервис → Версия 1С»: автоматический выбор или конкретная
    /// установленная версия; выбор сохраняется в QSettings (ADR-0091).
    void buildPlatformVersionMenu(QMenu* menu);
    void buildCentralWidget();
    /// Перекрашивает оболочку и (при rebuildViews) пересобирает открытые
    /// формы и галерею: их палитры читаются при создании контролов.
    /// `includeGallery = false` нужен, когда перестройку галереи уже
    /// инициировала она сама.
    void applyAppearance(bool rebuildViews = true, bool includeGallery = true);
    void toggleAppearance();
    void chooseFormTheme(const QString& id);
    void updateThemeChecks();
    void openDatabase();
    void openDatabaseFolder();
    /// «Файл → Открыть внешнюю обработку…» / «…внешний отчёт…»: спрашивает
    /// файл .epf/.erf и открывает его тем же путём, что общий «Открыть файл…».
    void openExternalObject(bool report);
    /// Создаёт пустую файловую базу без платформы 1С (ADR-0084) и открывает её.
    void createDatabase();
    bool openPath(const QString& path, FailureReport report);
    /// Открывает `.v8form` в конструкторе; при ошибке сообщает выбранным
    /// способом (диалог или панель «Сообщения»).
    bool openFormDesignFile(const QString& path, FailureReport report);
    void openFormDesignDialog();
    void saveCurrentForm();
    void saveCurrentFormAs();
    void closeCurrentForm();
    FormDesigner* currentDesigner() const;
    void addDesignerTab(FormDesigner* designer);
    void closeDesigner(FormDesigner* designer);
    bool maybeCloseDesigner(FormDesigner* designer);
    void updateDesignerActions();
    void createObjectInspectorDock();
    /// Левая док-панель «Структура формы»: дерево элементов активной формы,
    /// палитра конструктора и кнопки правки формы из базы (ADR-0167).
    void createFormStructureDock();
    /// Переводит доки на панели активного документа: у окна формы слева
    /// «Структура формы», справа свойства её элемента; у остальных документов
    /// наверх поднимается дерево метаданных, а панели формы остаются их
    /// закладкой.
    void updateDocumentPanels();
    /// Регистрирует панели документа в стеках доков и в карте для закрытия.
    void attachDocumentPanels(QWidget* document, QWidget* structure);
    void detachDocumentPanels(QWidget* document);
    /// Прячет правый док, не снимая галочку «Вид → Инспектор объектов»: док
    /// вернётся сам, когда пользователь выберет элемент формы.  Без этого
    /// пустой инспектор отнимал у формы треть ширины.
    void hideInspectorDockTemporarily();
    /// Раскладка доков между запусками: отстыкованная «Структура формы» или
    /// «Свойства» остаются там, где их оставили (ADR-0167).
    void saveUiState();
    void restoreUiState();
    FormView* currentFormView() const;
    void updateObjectInspectorForCurrentTab();
    void showMessagesDock();
    /// Показать свойства метаданных в док-инспекторе (не в центральной вкладке).
    void showMetadataInspector(const QString& title = {});
    void updateDesignerTabTitle(FormDesigner* designer);
    /// Дерево запуска без базы: корень «Конфигурация» и стандартные ветки 1С
    /// без объектов (ADR-0081, ADR-0082).
    void populateEmptyTree();
    void populateCfTree();
    /// Группа «Общие» с иконкой и полужирным шрифтом: одинакова у дерева
    /// открытой базы и у пустого дерева, чтобы пустой запуск не выглядел
    /// другой моделью.
    QTreeWidgetItem* addCommonGroupItem(QTreeWidgetItem* root);
    QTreeWidgetItem* addCfCategoryItem(QTreeWidgetItem* parent, int categoryIndex);
    QTreeWidgetItem* addCfPlaceholderItem(QTreeWidgetItem* parent, const QString& guid);
    QTreeWidgetItem* addCfObjectItem(QTreeWidgetItem* parent, int categoryIndex, int objectIndex);
    void loadCfSections(QTreeWidgetItem* item);
    void applyTreeFilter(const QString& text);
    bool filterTreeItem(QTreeWidgetItem* item, const QString& needle);
    void updateTreeHint();
    void runModule();
    void checkModule();
    /// Свойства корня, когда база не открыта: имя конфигурации и подсказка,
    /// как открыть базу (ADR-0081).
    void showEmptyConfigurationProperties();
    /// Инспектор узла пустого дерева: корень, группа «Общие» или стандартная
    /// ветка без объектов (ADR-0082).
    void showEmptyTreeProperties(QTreeWidgetItem* item);
    void showCfProperties(QTreeWidgetItem* item);
    /// Double click / Enter on a tree object: a common module opens its own
    /// source, as in the 1C configurator; every other object keeps showing
    /// properties.  A common module is a leaf — it has no composition.
    void activateCfObject(QTreeWidgetItem* item);
    /// Opens the content of a form or template entry referenced by the tree:
    /// 1C keeps the body in `<guid>.0` of the element source (ADR-0019).
    void openCfEntry(QTreeWidgetItem* item);
    /// Common part of `openFormByName`/`openTemplateByName`: finds the object
    /// and the composition entry, reads the payload and opens the tab.
    bool openContentByName(const QString& objectQuery, const QString& entryQuery,
                           v8::metadata::cf::SectionKind kind);
    /// Opens the body of a common form or common template: these objects are
    /// themselves the body, without a composition reference.
    void openObjectPayload(const v8::metadata::cf::Object& object);
    /// Highlights the tree node of the object that `openContentByName` found, so
    /// `--open-form`/`--open-template` shows the same object it opened even when
    /// two collections have objects with the same name.
    void selectCfObjectNode(const v8::metadata::cf::Object& object);
    /// Opens a parsed managed form in its own read-only tab.  `objectInfo`
    /// описывает объект метаданных: по нему двоичная форма из базы получает
    /// подписи реквизитов вместо UUID.  `catalogName`/`documentName` называют
    /// владельца формы: если он известен, форма из базы получает обработчики
    /// правки элементов (поле, группа, свойства), как у формы справочника.
    void openFormTab(const QString& title, const QString& elementName,
                     const std::vector<std::uint8_t>& payload,
                     const QString& catalogName = QString(),
                     const QString& formName = QString(),
                     const v8::form::ObjectInfo* objectInfo = nullptr,
                     const QString& documentName = QString());
    /// Opens a spreadsheet document (MXL) in its own tab: from a `.1CD` base it
    /// is the editor and «Сохранить» writes the body back into the base (P6),
    /// from a `.cf` container or as binary data it stays a read-only preview.
    void openTemplateTab(const QString& title, const QString& elementName,
                         const std::vector<std::uint8_t>& payload,
                         const BaseTemplateRef& ref);
    /// Заменяет или очищает тело нетабличного внешнего макета (шаг A4):
    /// пустой body удаляет элемент `<uuid>.0`; вкладка открывается заново.
    bool replaceExternalTemplateBody(const QString& elementName, const BaseTemplateRef& ref,
                                     const std::vector<std::uint8_t>& body);
    /// Создание макета объекта из дерева: диалог, запись описателя, пустое тело
    /// MXL и открытие редактора (P6).
    void addObjectTemplateFromTree(int categoryIndex, int objectIndex);
    /// Удаление макета объекта из дерева: подтверждение, запись через
    /// `removeObjectTemplate`, бэкап базы и перечитывание дерева.
    void deleteObjectTemplateFromTree(const QString& kind, const QString& objectName,
                                      const QString& templateName);
    /// Сохранение макета из базы в тело базы: проверка документа и round-trip,
    /// подтверждение, бэкап и перечитывание дерева (§5.10 плана).
    /// `interactive == false` — скриптовый прогон `--save-template`: без
    /// вопроса о записи, но с той же проверкой и бэкапом.
    bool saveBaseTemplate(v8::mxledit::MxlEditor* editor, bool interactive = true);
    /// Ставит вкладку редактора макета на рабочую область и подписывается на
    /// её сообщения: заголовок с пометкой правки, статус, undo.
    void addMxlEditorTab(v8::mxledit::MxlEditor* editor, const QString& key);
    /// Спрашивает о несохранённых правках макета; false — закрывать нельзя.
    bool maybeCloseMxlEditor(v8::mxledit::MxlEditor* editor);
    /// Сохранение конкретного редактора: файл уже выбран или спрашивается.
    bool saveMxlEditor(v8::mxledit::MxlEditor* editor);
    /// Adds (or activates) a content tab keyed by `key`; returns the widget.
    QWidget* addContentTab(const QString& key, const QString& title, QWidget* content);
    /// Shows a read-only message in a content tab, e.g. why a form cannot be
    /// opened or that a template holds binary data.
    void showContentMessage(const QString& key, const QString& title, const QString& text);
    void appendOutput(const QString& text);
    /// Сообщает в «Сообщения» о первой конфигурации, созданной записью на
    /// пустой базе, и о сброшенных кэшах (ADR-0033, ADR-0085).
    void appendConfigurationBootstrapOutput(bool configurationCreated, std::size_t cachesReset);
    /// Обновляет строку состояния «Открыто: …» по прочитанной конфигурации:
    /// после записи число объектов меняется, и старое значение врёт.
    void updateOpenStatus();

    /// Right-click menu of the tree: the root node opens the four root
    /// modules and a metadata object opens its own modules, exactly as the 1C
    /// configurator does.
    void showTreeContextMenu(const QPoint& position);
    /// Пункт «Добавить справочник…» контекстного меню ветки «Справочники»:
    /// имя, подтверждение, запись.  Составная часть `createCatalog`.
    void addCatalogFromTree();
    /// Создаёт общий модуль тем же писателем, что и `1cd addmodule`.
    void addCommonModuleFromTree();
    /// Создаёт управляемую форму в выбранной выгрузке конфигурации и
    /// открывает её XML; в `.1CD` форма попадает последующей загрузкой.
    void createFormFromDump(const QString& catalogName);
    /// Создаёт пустую форму прямо в `.1CD` и при необходимости применяет
    /// CONFIGSAVE собственным применением, без Конфигуратора.
    void createFormInDatabase(const QString& catalogName);
    void renameFormInDatabase(const QString& catalogName, const QString& formName);
    void deleteFormInDatabase(const QString& catalogName, const QString& formName);
    void createExchangePlanForm(const QString& planName);
    void renameExchangePlanForm(const QString& planName, const QString& formName);
    void deleteExchangePlanForm(const QString& planName, const QString& formName);
    /// Формы документа: пустая форма создаётся нативно в `.1CD` или в
    /// платформенной выгрузке, имя и удаление правятся без Конфигуратора
    /// (ADR-0165).
    void createDocumentFormInDatabase(const QString& documentName);
    void createDocumentFormFromDump(const QString& documentName);
    void renameDocumentForm(const QString& documentName, const QString& formName);
    void deleteDocumentForm(const QString& documentName, const QString& formName);
    void addFieldToFormInDatabase(const QString& objectName, const QString& formName,
                                  const QString& suggestedGroup = QString());
    /// Сохраняет свойства элемента формы, изменённые Object Inspector, в
    /// бинарный payload.  `eventsChanged` включает запись набора обработчиков:
    /// сохранение одних свойств не перезаписывает записи событий (ADR-0195).
    /// Возвращает false и текст ошибки для диалога.
    bool updateFormItemInDatabase(const QString& objectName, const QString& formName,
                                  const v8::form::Item& item, bool eventsChanged,
                                  QString* error);
    /// Сохранение свойств заголовка формы и/или событий самой формы из панели
    /// свойств (ADR-0197): обе записи лежат в заголовке двоичной формы, поэтому
    /// пишутся одной стадией и одним применением конфигурации.  События
    /// заменяются целиком, заготовки процедур дописываются в модуль формы
    /// (ADR-0196).
    bool updateFormSettingsInDatabase(const QString& objectName, const QString& formName,
                                      const v8::form::Form& form, bool headerChanged,
                                      bool eventsChanged, QString* error);
    /// История правок формы из базы: снимок — текст бинарной записи payload.
    /// Восстановление идёт общим писателем staged-конфигурации и перечитывает
    /// открытую вкладку; меняется только payload выбранной формы (ADR-0244).
    bool readFormPayloadSnapshotInDatabase(const QString& objectName,
                                           const QString& formName, QByteArray* bytes,
                                           QString* error);
    bool restoreFormPayloadInDatabase(const QString& objectName, const QString& formName,
                                      const QByteArray& bytes, QString* error);
    void removeFieldFromFormInDatabase(const QString& objectName, const QString& formName);
    void moveFieldInFormInDatabase(const QString& objectName, const QString& formName,
                                   bool up);
    void editFieldInFormDatabase(const QString& objectName, const QString& formName);
    /// Общая запись поля формы (диалог и smoke-путь): staged-конфигурация,
    /// применение без платформы и обновление открытой вкладки.  Ошибка
    /// возвращается текстом, чтобы вызвать диалог или сообщение в «Сообщения».
    bool writeFieldToFormInDatabase(const QString& objectName, const QString& formName,
                                    const QString& fieldName, const QString& attribute,
                                    const QString& title, const QString& groupName,
                                    QString* error);
    void addGroupToFormInDatabase(const QString& objectName, const QString& formName);
    /// Кнопка формы из базы: диалог (имя, заголовок, команда, обработчик) и
    /// общий писатель, которым пользуется и smoke-путь `--form-add-button`.
    void addButtonToFormInDatabase(const QString& objectName, const QString& formName);
    bool writeButtonToFormInDatabase(const QString& objectName, const QString& formName,
                                     const QString& name, const QString& title,
                                     const QString& command, const QString& action,
                                     const QString& container, QString* error);
    /// Надпись формы из базы: тот же путь, что у кнопки, но контейнер
    /// выбирает дерево — группа кладёт надпись внутрь себя (ADR-0179).
    bool writeDecorationToFormInDatabase(const QString& objectName, const QString& formName,
                                         const QString& name, const QString& title,
                                         const QString& container, QString* error);
    /// Группа страниц и страница формы из базы (ADR-0180): запись снята с
    /// платформы, контейнер (группа или страница) выбирает дерево.
    bool writePagesToFormInDatabase(const QString& objectName, const QString& formName,
                                    const QString& name, const QString& title,
                                    const QString& container, QString* error);
    bool writePageToFormInDatabase(const QString& objectName, const QString& formName,
                                   const QString& pages, const QString& name,
                                   const QString& title, QString* error);
    /// Удаление и порядок элемента формы из базы (ADR-0177): их вызывают
    /// дерево структуры формы (ADR-0178) и smoke-пути `--form-remove-item`/
    /// `--form-move-item`.  Открытая вкладка перечитывается внутри.
    bool removeFormItemFromDatabase(const QString& objectName, const QString& formName,
                                    const QString& itemName, QString* error);
    bool moveFormItemInDatabase(const QString& objectName, const QString& formName,
                                const QString& itemName, int offset, QString* error);
    /// Внешняя управляемая форма (.epf/.erf): те же DTO, что у формы из базы,
    /// но запись идёт в контейнер внешними функциями external_object.h.
    bool updateFormItemInExternal(const QString& formName, const v8::form::Item& item,
                                  bool eventsChanged, QString* error);
    bool updateFormSettingsInExternal(const QString& formName, const v8::form::Form& form,
                                      bool headerChanged, bool eventsChanged,
                                      QString* error);
    bool writeGroupToFormInExternal(const QString& formName, const QString& name,
                                    const QString& title, int orientation, int behavior,
                                    int representation, int showTitle, int collapsed,
                                    QString* error);
    void addGroupToFormInExternal(const QString& formName);
    bool writeButtonToFormInExternal(const QString& formName, const QString& name,
                                     const QString& title, const QString& command,
                                     const QString& action, const QString& container,
                                     QString* error);
    bool writeDecorationToFormInExternal(const QString& formName, const QString& name,
                                         const QString& title, const QString& container,
                                         QString* error);
    bool writePagesToFormInExternal(const QString& formName, const QString& name,
                                    const QString& title, const QString& container,
                                    QString* error);
    bool writePageToFormInExternal(const QString& formName, const QString& pages,
                                   const QString& name, const QString& title, QString* error);
    bool removeFormItemFromExternal(const QString& formName, const QString& itemName,
                                    QString* error);
    bool moveFormItemFromExternal(const QString& formName, const QString& itemName,
                                  int offset, QString* error);
    bool writeFieldToFormInExternal(const QString& formName, const QString& fieldName,
                                    const QString& attribute, const QString& title,
                                    const QString& groupName, QString* error);
    bool writeFieldToGroupInExternal(const QString& formName, const QString& field,
                                     const QString& group, QString* error);
    bool writeFieldOutOfGroupInExternal(const QString& formName, const QString& field,
                                        const QString& group, QString* error);
    bool writeFieldOrderInExternal(const QString& formName, const QString& group,
                                   const QString& field, bool up, QString* error);
    /// Открытая вкладка FormView внешней формы по имени формы в составе
    /// внешнего объекта (nullptr, если форма не открыта).
    FormView* openExternalFormView(const QString& formName) const;
    /// UUID формы внешнего объекта по её имени в текущей конфигурации.
    std::u16string externalFormUuid(const QString& formName) const;
    /// Сохраняет несохранённый текст модуля открытой внешней формы перед
    /// правкой, которая перечитает форму (иначе правки модуля потерялись бы).
    bool flushOpenFormModuleBeforeWrite(const QString& formName, QString* error);
    /// Сохраняет несохранённые модули всех открытых внешних форм перед
    /// правкой, которая переписывает несколько форм (очистка ссылок).
    bool flushOpenFormModulesBeforeWrite(QString* error);
    /// Перечитывает все открытые вкладки внешних форм после такой правки.
    void refreshOpenExternalFormViews();
    /// Общая запись команды внешней формы (диалог и `--form-command-set`).
    bool applyExternalFormCommandUpdate(const QString& formName, const QString& commandName,
                                        const QString& newName, const QString& synonym,
                                        const QString& action, QString* error);
    bool writeExternalFormCommandUpdate(const QString& formName, const QString& commandName,
                                        const std::optional<std::u16string>& newName,
                                        const std::optional<std::u16string>& synonym,
                                        const std::optional<std::u16string>& action,
                                        std::u16string formUuid, QString* error);
    /// Закрытие вкладки с несохранённым модулем внешней формы: спросить,
    /// сохранять ли его.  false — пользователь отменил закрытие.
    bool maybeCloseFormView(FormView* view);
    bool confirmDiscardOpenFormModules();
    /// Читает разобранную форму внешнего объекта (для диалогов команд и
    /// проверки ссылок на команды).
    bool readExternalFormForEdit(const QString& formName, v8::form::Form* form,
                                 std::u16string* formUuid, QString* error);
    /// Перечитывает открытую вкладку формы после правки в базе: FormView
    /// держит разобранную модель, а не ссылку на базу.
    void refreshOpenFormView(const std::u16string& formUuid, const QString& formName,
                             const QString& selectName);
    /// Перенос поля в группу или на страницу из базы (ADR-0181): общий путь
    /// пункта «Поле в группу…» и smoke-пути `--form-move-field-group`.
    bool writeFieldToGroupInDatabase(const QString& objectName, const QString& formName,
                                     const QString& field, const QString& group,
                                     QString* error);
    /// Возврат поля на верхний уровень и перестановка внутри группы (ADR-0182):
    /// общие пути пунктов «Поле из группы…», «Поле в группе выше/ниже…» и
    /// smoke-путей `--form-move-field-out`, `--form-move-field-in-group`.
    bool writeFieldOutOfGroupInDatabase(const QString& objectName, const QString& formName,
                                        const QString& field, const QString& group,
                                        QString* error);
    bool writeFieldOrderInDatabase(const QString& objectName, const QString& formName,
                                   const QString& group, const QString& field, bool up,
                                   QString* error);
    void moveFieldToGroupInDatabase(const QString& objectName, const QString& formName);
    void moveFieldOutOfGroupInDatabase(const QString& objectName, const QString& formName);
    void moveFieldInGroupInDatabase(const QString& objectName, const QString& formName,
                                    bool up);
    void renameGroupInDatabase(const QString& objectName, const QString& formName);
    void deleteGroupInDatabase(const QString& objectName, const QString& formName);
    /// Пункты правки элементов формы в контекстном меню её узла: общие для
    /// формы справочника и документа — писатели ищут владельца по имени.
    void addFormElementsMenu(QMenu& menu, const QString& objectName,
                             const QString& formName);
    /// Ветка коллекции — «Справочники» по каталогу 1С, а не по подписи: у
    /// пустой конфигурации ветка есть, а коллекции в файле нет.
    bool isCatalogBranch(const QTreeWidgetItem* item) const;
    /// Есть ли уже справочник с таким именем: проверка имени для диалога, до
    /// закрытия базы.
    bool catalogNameTaken(const QString& name) const;
    /// Opens a root module in its own read-only tab; does nothing when the
    /// configuration has no such module.
    void openRootModule(int moduleIndex);
    /// Opens one module of a metadata object («Модуль объекта», …) in its own
    /// read-only tab.
    void openObjectModule(int categoryIndex, int objectIndex, int moduleIndex);
    void openExchangePlanCommandModule(int categoryIndex, int objectIndex, int entryIndex);
    /// Модуль справочника, привязанный к вкладке: правки пишутся в базу
    /// (ADR-0040).  Вкладки остальных объектов остаются «только чтение».
    struct CatalogModuleBinding {
        std::u16string objectName;
        v8::metadata::CatalogModuleKind kind;
        /// Модуль общего модуля: пишется updateCommonModule, а не модуль
        /// справочника.
        bool commonModule = false;
        /// Корневой модуль конфигурации: пишется updateRootModule.
        bool rootModule = false;
        /// Модуль команды плана обмена: пишется updateExchangePlanCommandModule.
        bool commandModule = false;
        /// Модуль внешней обработки/отчёта: пишется в контейнер .epf/.erf.
        bool externalModule = false;
        std::u16string planName;
        std::u16string commandName;
        v8::metadata::cf::RootModuleKind rootKind =
            v8::metadata::cf::RootModuleKind::ManagedApplication;
    };
    /// Создает (или активирует) вкладку модуля; параметр `elementName` служит идентификатором, 
    /// благодаря чему один и тот же модуль никогда не открывается дважды.
    /// `tabKey` заменяет имя элемента в
    /// качестве ключа вкладки, когда имени ещё нет: у пустой базы корневой
    /// модуль получает имя только при сохранении (ADR-0085).
    void openModuleTab(const QString& title, const QString& elementName, const QString& text,
                       bool present, const CatalogModuleBinding* binding = nullptr,
                       const QString& tabKey = QString());
    /// Сохраняет текст текущей вкладки модуля справочника; false — нечего
    /// сохранять или запись отклонена.
    bool saveCurrentModule();
    /// Пишет модуль в базу тем же путём, что и вкладка (ADR-0040).
    bool writeCatalogModule(const CatalogModuleBinding& binding, const QString& text,
                            QString* error);
    /// Перечитывает конфигурацию после записи, не закрывая вкладки: имена
    /// элементов не меняются, поэтому открытые модули остаются валидными.
    bool reloadConfigurationSilently();
    /// Closes the tabs opened for a previously opened base.
    void closeModuleTabs();
    /// Root modules of the open base, read once and cached.
    const std::vector<v8::metadata::cf::RootModule>& rootModules();
    /// Editor of the current tab when it is a root module tab, otherwise the
    /// editor of the bundled BSL example.  After a run the «Сообщения» tab is
    /// active, so the last module tab stays the source of the next run.
    QPlainTextEdit* currentModuleEditor() const;

    std::unique_ptr<v8::metadata::cf::Reader> cfReader_;
    QString cfPath_;
    /// Имена элементов стиля конфигурации: GUID → имя.  Двоичная форма
    /// ссылается на стиль GUID-ом, а раскраска формы знает только имя.
    std::vector<std::pair<std::u16string, std::u16string>> styleNames_;
    /// Имена общих картинок конфигурации: GUID → имя.  Двоичная форма
    /// ссылается на картинку GUID-ом, а пиктограмму команды рендерер выбирает
    /// по имени («Отчеты», «Печать», «ЗаполнитьФорму»), — ADR-0135.
    std::vector<std::pair<std::u16string, std::u16string>> pictureNames_;
    QTreeWidget* tree_ = nullptr;
    QLineEdit* treeFilter_ = nullptr;
    QLabel* treeHint_ = nullptr;
    QWidget* navPanel_ = nullptr;
    QDockWidget* metadataDock_ = nullptr;
    QDockWidget* structureDock_ = nullptr;
    QDockWidget* objectInspectorDock_ = nullptr;
    QDockWidget* outputDock_ = nullptr;
    QAction* structureDockAction_ = nullptr;
    /// Восстановлена ли раскладка доков из QSettings: тогда стартовый показ
    /// «Сообщений» не должен сбрасывать сохранённую высоту панели.
    bool uiStateRestored_ = false;
    /// Стек доков: по странице на документ, чтобы при переключении окон
    /// показывать панели именно активной формы.  Документ → страница.
    QStackedWidget* structureStack_ = nullptr;
    QHash<QWidget*, QWidget*> structurePages_;
    QHash<QWidget*, QWidget*> documentInspectorPages_;
    ObjectInspector* objectInspector_ = nullptr;
    QAction* inspectorDockAction_ = nullptr;
    QAction* metadataDockAction_ = nullptr;
    QAction* outputDockAction_ = nullptr;
    QAction* newFormAction_ = nullptr;
    QAction* openFormAction_ = nullptr;
    QAction* saveFormAction_ = nullptr;
    QAction* saveModuleAction_ = nullptr;
    QAction* updateDbAction_ = nullptr;
    QAction* saveFormAsAction_ = nullptr;
    QAction* closeFormAction_ = nullptr;
    QAction* undoFormAction_ = nullptr;
    QAction* redoFormAction_ = nullptr;
    QAction* deleteFormAction_ = nullptr;
    QAction* duplicateFormAction_ = nullptr;
    QLabel* themeStatus_ = nullptr;
    /// Подпись сборки в строке состояния: отличает запущенный exe от соседней
    /// старой сборки (ADR-0128).
    QLabel* buildStatus_ = nullptr;
    QAction* darkAction_ = nullptr;
    QHash<QString, QAction*> themeActions_;
    QPlainTextEdit* editor_ = nullptr;
    QPlainTextEdit* output_ = nullptr;
    /// Вкладка «Свойства»: палитра объекта для узла метаданных и плоская
    /// таблица для остальных узлов дерева (корень, коллекции, состав).
    QStackedWidget* propertiesStack_ = nullptr;
    QStackedWidget* objectInspectorStack_ = nullptr;
    QTableWidget* properties_ = nullptr;
    ObjectPalette* objectPalette_ = nullptr;
    DocumentArea* tabs_ = nullptr;
    QWidget* moduleTab_ = nullptr;
    QWidget* outputTab_ = nullptr;
    std::vector<v8::metadata::cf::RootModule> rootModules_;
    bool rootModulesLoaded_ = false;
    /// Элемент модуля (`<guid>.0`, …) → вкладка: при повторном открытии того же модуля 
    /// происходит переход к уже существующей вкладке, а не создание дубликата.    
    QHash<QString, QWidget*> moduleTabs_;
    /// Вкладки с формами и шаблонами, идентифицируемые по имени элемента (`<guid>.0`), 
    /// благодаря чему одна и та же форма никогда не открывается дважды.
    QHash<QString, QWidget*> contentTabs_;
    /// Картинки формы по ссылке: повторный разбор формы не должен заново
    /// читать payload картинки из базы.
    QHash<QString, QPixmap> formPictureCache_;
    /// Вкладки конструктора форм.  Они не принадлежат базе и не закрываются
    /// при открытии другого `.cf`/`.1CD`.
    QHash<QWidget*, FormDesigner*> designerTabs_;
    QHash<QString, FormDesigner*> designerPaths_;
    /// Вкладки редактора макета (P5).  Они тоже не принадлежат базе: макет
    /// открывается из файла и в файл сохраняется.
    QHash<QWidget*, v8::mxledit::MxlEditor*> mxlEditors_;
    /// Макеты из базы (P6): вкладка редактора → что писать при сохранении.
    /// Вкладки без записи здесь — файлы `.mxl` с диска.
    QHash<v8::mxledit::MxlEditor*, BaseTemplateRef> baseTemplates_;
    QAction* newMxlAction_ = nullptr;
    QAction* openMxlAction_ = nullptr;
    QAction* saveMxlAction_ = nullptr;
    QAction* saveMxlAsAction_ = nullptr;
    int mxlNewCounter_ = 0;
    QHash<QWidget*, QPlainTextEdit*> moduleTabEditors_;
    QHash<QWidget*, CatalogModuleBinding> moduleBindings_;
    QHash<QWidget*, bool> moduleDirty_;
    /// Последняя выбранная вкладка модуля: сохраняет состояние «Выполнить» для модуля, 
    /// открытого пользователем, даже если после получения результата представление 
    /// переключается на вкладку «Сообщения».    
    QWidget* lastModuleTab_ = nullptr;
    /// Для какого документа прошлый updateDocumentPanels() выбирал доки.
    /// При входе в форму дерево метаданных и пустая панель сообщений
    /// временно убираются: в верхней панели уже есть встроенное дерево формы,
    /// а предпросмотру нужна высота.  При выходе из формы прежняя видимость
    /// возвращается.
    QWidget* lastPanelDocument_ = nullptr;
    bool metadataDockHiddenForForm_ = false;
    bool structureDockHiddenForForm_ = false;
    bool outputDockHiddenForForm_ = false;
};
