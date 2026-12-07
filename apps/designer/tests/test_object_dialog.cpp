#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>

#include "object_dialog.h"
#include "accumulation_register_dialog.h"
#include "test_framework.h"
#include "v8/metadata/object_kinds.h"

/// Диалог объекта общего движка: поля строятся по реестру вида, значения
/// свойств переживают заполнение и чтение, число платформы выбирает то же
/// значение, что и имя (ADR-0103).
V8_TEST(object_dialog_reads_kind_properties) {
    ObjectDialog dialog(QStringLiteral("CommandGroup"));
    ObjectForm form;
    form.name = QStringLiteral("Группа");
    form.synonym = QStringLiteral("Группа синоним");
    form.comment = QStringLiteral("Комментарий");
    form.properties.append({QStringLiteral("CATEGORY"), QStringLiteral("ActionsPanel")});
    form.properties.append({QStringLiteral("REPRESENTATION"), QStringLiteral("Auto")});
    dialog.setValues(form);

    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Группа");
    CHECK_EQ(result.synonym.toStdString(), "Группа синоним");
    CHECK_EQ(result.properties.size(), 2);
    CHECK_EQ(result.properties.at(0).first.toStdString(), "CATEGORY");
    CHECK_EQ(result.properties.at(0).second.toStdString(), "ActionsPanel");
    CHECK_EQ(result.properties.at(1).second.toStdString(), "Auto");

    // Значение из конфигурации приходит числом платформы: «8» — та же
    // командная панель формы, что и FormCommandBar.
    ObjectForm numeric;
    numeric.properties.append({QStringLiteral("CATEGORY"), QStringLiteral("8")});
    dialog.setValues(numeric);
    CHECK_EQ(dialog.form().properties.at(0).second.toStdString(), "FormCommandBar");

    // Свойства по умолчанию — из шаблона вида: «Панель действий» и «Авто».
    ObjectDialog fresh(QStringLiteral("CommandGroup"));
    const ObjectForm defaults = fresh.form();
    CHECK_EQ(defaults.properties.size(), 2);
    CHECK_EQ(defaults.properties.at(0).second.toStdString(), "ActionsPanel");
    CHECK_EQ(defaults.properties.at(1).second.toStdString(), "Auto");

    // Неизвестный вид — диалог без свойств, только общие поля.
    ObjectDialog unknown(QStringLiteral("НетТакогоВида"));
    CHECK(unknown.form().properties.isEmpty());
}

/// Вид без настраиваемых свойств: заголовок диалога берётся из реестра, полей
/// свойств нет, а общие поля заполняются и читаются как обычно (ADR-0103).
V8_TEST(object_dialog_kind_without_properties) {
    ObjectDialog dialog(QStringLiteral("SettingsStorage"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Хранилище настроек");

    ObjectForm form;
    form.name = QStringLiteral("Хранилище1");
    form.synonym = QStringLiteral("Основное");
    form.comment = QStringLiteral("Комментарий");
    dialog.setValues(form);

    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Хранилище1");
    CHECK_EQ(result.synonym.toStdString(), "Основное");
    CHECK_EQ(result.comment.toStdString(), "Комментарий");
    CHECK(result.properties.isEmpty());

    // Неизвестный вид остаётся с нейтральным заголовком, но с теми же полями.
    ObjectDialog unknown(QStringLiteral("НетТакогоВида"));
    CHECK_EQ(unknown.windowTitle().toStdString(), "Объект метаданных");
}

/// Свойства-ссылки: в диалоге это путь объекта метаданных, а не UUID, а пустая
/// ссылка и пустой список показываются пустым полем — служебный текст пустого
/// списка из шаблона в форму не попадает (ADR-0105).
V8_TEST(object_dialog_reference_properties) {
    ObjectDialog parameter(QStringLiteral("FunctionalOptionsParameter"));
    CHECK_EQ(parameter.windowTitle().toStdString(), "Параметр функциональной опции");
    const ObjectForm empty = parameter.form();
    CHECK_EQ(empty.properties.size(), 1);
    if (empty.properties.size() == 1) {
        CHECK_EQ(empty.properties.at(0).first.toStdString(), "USE");
        CHECK(empty.properties.at(0).second.isEmpty());
    }

    ObjectForm form;
    form.properties.append({QStringLiteral("USE"),
                            QStringLiteral("Catalog.Организации; Document.Заказ")});
    parameter.setValues(form);
    CHECK_EQ(parameter.form().properties.at(0).second.toStdString(),
             "Catalog.Организации; Document.Заказ");

    // Опция: хранение обязательно и пусто, состав пуст, режим — по умолчанию.
    ObjectDialog option(QStringLiteral("FunctionalOption"));
    CHECK_EQ(option.windowTitle().toStdString(), "Функциональная опция");
    const ObjectForm defaults = option.form();
    CHECK_EQ(defaults.properties.size(), 3);
    if (defaults.properties.size() == 3) {
        CHECK(defaults.properties.at(0).second.isEmpty());
        CHECK(defaults.properties.at(1).second.isEmpty());
        CHECK_EQ(defaults.properties.at(2).second.toStdString(), "false");
    }
    ObjectForm filled;
    filled.properties.append({QStringLiteral("LOCATION"), QStringLiteral("Constant.УчетПоСкладам")});
    filled.properties.append({QStringLiteral("CONTENT"), QStringLiteral("Catalog.Валюты")});
    option.setValues(filled);
    const ObjectForm result = option.form();
    CHECK_EQ(result.properties.at(0).second.toStdString(), "Constant.УчетПоСкладам");
    CHECK_EQ(result.properties.at(1).second.toStdString(), "Catalog.Валюты");
}

/// Определяемый тип: единственное свойство — набор типов, в диалоге это пути
/// объектов через `;`, пустой набор показывается пустым полем (ADR-0106).
V8_TEST(object_dialog_defined_type) {
    ObjectDialog dialog(QStringLiteral("DefinedType"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Определяемый тип");
    const ObjectForm empty = dialog.form();
    CHECK_EQ(empty.properties.size(), 1);
    if (empty.properties.size() == 1) {
        CHECK_EQ(empty.properties.at(0).first.toStdString(), "TYPE");
        CHECK(empty.properties.at(0).second.isEmpty());
    }

    ObjectForm form;
    form.name = QStringLiteral("ТипСсылки");
    form.properties.append(
        {QStringLiteral("TYPE"), QStringLiteral("Catalog.Товары; Document.Заказ")});
    dialog.setValues(form);
    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "ТипСсылки");
    CHECK_EQ(result.properties.size(), 1);
    if (result.properties.size() == 1) {
        CHECK_EQ(result.properties.at(0).second.toStdString(), "Catalog.Товары; Document.Заказ");
    }
}

/// Общая команда: группа команд обязательна и задаётся путём объекта,
/// отображение и флаги — именованные значения, которые диалог показывает
/// подписями конфигуратора (ADR-0107).
V8_TEST(object_dialog_common_command) {
    ObjectDialog dialog(QStringLiteral("CommonCommand"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Общая команда");
    const ObjectForm defaults = dialog.form();
    CHECK_EQ(defaults.properties.size(), 5);
    if (defaults.properties.size() == 5) {
        CHECK_EQ(defaults.properties.at(0).first.toStdString(), "GROUP");
        CHECK(defaults.properties.at(0).second.isEmpty());
        CHECK_EQ(defaults.properties.at(1).first.toStdString(), "REPRESENTATION");
        CHECK_EQ(defaults.properties.at(1).second.toStdString(), "Auto");
        CHECK_EQ(defaults.properties.at(2).second.toStdString(), "Single");
        CHECK_EQ(defaults.properties.at(3).second.toStdString(), "false");
        CHECK_EQ(defaults.properties.at(4).second.toStdString(), "false");
    }

    ObjectForm form;
    form.name = QStringLiteral("Команда");
    form.synonym = QStringLiteral("Команда синоним");
    form.properties.append(
        {QStringLiteral("GROUP"), QStringLiteral("CommandGroup.Информация")});
    form.properties.append({QStringLiteral("REPRESENTATION"), QStringLiteral("PictureAndText")});
    form.properties.append({QStringLiteral("PARAMETER_USE"), QStringLiteral("Multiple")});
    form.properties.append({QStringLiteral("MODIFIES_DATA"), QStringLiteral("true")});
    form.properties.append({QStringLiteral("INCLUDE_HELP"), QStringLiteral("true")});
    dialog.setValues(form);
    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Команда");
    CHECK_EQ(result.synonym.toStdString(), "Команда синоним");
    CHECK_EQ(result.properties.size(), 5);
    if (result.properties.size() == 5) {
        CHECK_EQ(result.properties.at(0).second.toStdString(), "CommandGroup.Информация");
        CHECK_EQ(result.properties.at(1).second.toStdString(), "PictureAndText");
        CHECK_EQ(result.properties.at(2).second.toStdString(), "Multiple");
        CHECK_EQ(result.properties.at(3).second.toStdString(), "true");
        CHECK_EQ(result.properties.at(4).second.toStdString(), "true");
    }

    // Числа платформы выбирают те же значения, что и имена.
    ObjectForm numeric;
    numeric.properties.append({QStringLiteral("REPRESENTATION"), QStringLiteral("1")});
    numeric.properties.append({QStringLiteral("PARAMETER_USE"), QStringLiteral("1")});
    dialog.setValues(numeric);
    CHECK_EQ(dialog.form().properties.at(1).second.toStdString(), "Picture");
    CHECK_EQ(dialog.form().properties.at(2).second.toStdString(), "Multiple");
}

/// Общая форма: вид с payload-файлом тела формы, но без правимых свойств в
/// описателе — диалог показывает только общие поля (ADR-0108).
V8_TEST(object_dialog_common_form) {
    ObjectDialog dialog(QStringLiteral("CommonForm"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Общая форма");
    CHECK(dialog.form().properties.isEmpty());

    ObjectForm form;
    form.name = QStringLiteral("Форма1");
    form.synonym = QStringLiteral("Форма синоним");
    form.comment = QStringLiteral("Комментарий");
    dialog.setValues(form);
    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Форма1");
    CHECK_EQ(result.synonym.toStdString(), "Форма синоним");
    CHECK_EQ(result.comment.toStdString(), "Комментарий");
    CHECK(result.properties.isEmpty());
}
/// Общая картинка и общий макет: диалог строится по реестру — два флага
/// доступности картинки и тип макета, числа платформы выбирают те же значения,
/// что и имена (ADR-0109).
V8_TEST(object_dialog_common_picture_and_template) {
    ObjectDialog picture(QStringLiteral("CommonPicture"));
    CHECK_EQ(picture.windowTitle().toStdString(), "Общая картинка");
    const ObjectForm pictureDefaults = picture.form();
    CHECK_EQ(pictureDefaults.properties.size(), 2);
    if (pictureDefaults.properties.size() == 2) {
        CHECK_EQ(pictureDefaults.properties.at(0).first.toStdString(), "CHOICE");
        CHECK_EQ(pictureDefaults.properties.at(0).second.toStdString(), "false");
        CHECK_EQ(pictureDefaults.properties.at(1).first.toStdString(), "APPEARANCE");
        CHECK_EQ(pictureDefaults.properties.at(1).second.toStdString(), "false");
    }
    ObjectForm pictureForm;
    pictureForm.properties.append({QStringLiteral("CHOICE"), QStringLiteral("true")});
    pictureForm.properties.append({QStringLiteral("APPEARANCE"), QStringLiteral("0")});
    picture.setValues(pictureForm);
    const ObjectForm pictureResult = picture.form();
    CHECK_EQ(pictureResult.properties.at(0).second.toStdString(), "true");
    CHECK_EQ(pictureResult.properties.at(1).second.toStdString(), "false");

    ObjectDialog templ(QStringLiteral("CommonTemplate"));
    CHECK_EQ(templ.windowTitle().toStdString(), "Общий макет");
    const ObjectForm templateDefaults = templ.form();
    CHECK_EQ(templateDefaults.properties.size(), 1);
    if (templateDefaults.properties.size() == 1) {
        CHECK_EQ(templateDefaults.properties.at(0).first.toStdString(), "TYPE");
        CHECK_EQ(templateDefaults.properties.at(0).second.toStdString(), "SpreadsheetDocument");
    }
    // Число платформы выбирает то же значение, что и имя: 4 — текстовый документ.
    ObjectForm numeric;
    numeric.properties.append({QStringLiteral("TYPE"), QStringLiteral("4")});
    templ.setValues(numeric);
    CHECK_EQ(templ.form().properties.at(0).second.toStdString(), "TextDocument");
}

/// XDTO-пакет, Web-сервис и HTTP-сервис: диалог строится по реестру — текст
/// свойств, автоматическое имя файла публикации и числа платформы (ADR-0110).
V8_TEST(object_dialog_services) {
    ObjectDialog xdto(QStringLiteral("XDTOPackage"));
    CHECK_EQ(xdto.windowTitle().toStdString(), "XDTO-пакет");
    const ObjectForm xdtoDefaults = xdto.form();
    CHECK_EQ(xdtoDefaults.properties.size(), 1);
    if (xdtoDefaults.properties.size() == 1) {
        CHECK_EQ(xdtoDefaults.properties.at(0).first.toStdString(), "NAMESPACE");
        CHECK(xdtoDefaults.properties.at(0).second.isEmpty());
    }
    ObjectForm xdtoForm;
    xdtoForm.properties.append({QStringLiteral("NAMESPACE"),
                                QStringLiteral("http://example.org/xdto")});
    xdto.setValues(xdtoForm);
    CHECK_EQ(xdto.form().properties.at(0).second.toStdString(), "http://example.org/xdto");

    // Файл публикации в диалоге пуст: имя подставляет движок при создании.
    ObjectDialog web(QStringLiteral("WebService"));
    CHECK_EQ(web.windowTitle().toStdString(), "Web-сервис");
    const ObjectForm webDefaults = web.form();
    CHECK_EQ(webDefaults.properties.size(), 3);
    if (webDefaults.properties.size() == 3) {
        CHECK_EQ(webDefaults.properties.at(0).first.toStdString(), "NAMESPACE");
        CHECK_EQ(webDefaults.properties.at(1).first.toStdString(), "FILE");
        CHECK(webDefaults.properties.at(1).second.isEmpty());
        CHECK_EQ(webDefaults.properties.at(2).first.toStdString(), "REUSE");
        CHECK_EQ(webDefaults.properties.at(2).second.toStdString(), "DontUse");
    }
    ObjectForm webForm;
    webForm.properties.append({QStringLiteral("NAMESPACE"),
                               QStringLiteral("http://example.org/ws")});
    webForm.properties.append({QStringLiteral("FILE"), QStringLiteral("svc.1cws")});
    webForm.properties.append({QStringLiteral("REUSE"), QStringLiteral("AutoUse")});
    web.setValues(webForm);
    const ObjectForm webResult = web.form();
    CHECK_EQ(webResult.properties.at(0).second.toStdString(), "http://example.org/ws");
    CHECK_EQ(webResult.properties.at(1).second.toStdString(), "svc.1cws");
    CHECK_EQ(webResult.properties.at(2).second.toStdString(), "AutoUse");
    // Число платформы выбирает то же значение, что и имя: 1 — использовать.
    ObjectForm webNumeric;
    webNumeric.properties.append({QStringLiteral("REUSE"), QStringLiteral("1")});
    web.setValues(webNumeric);
    CHECK_EQ(web.form().properties.at(2).second.toStdString(), "Use");

    ObjectDialog http(QStringLiteral("HTTPService"));
    CHECK_EQ(http.windowTitle().toStdString(), "HTTP-сервис");
    const ObjectForm httpDefaults = http.form();
    CHECK_EQ(httpDefaults.properties.size(), 2);
    if (httpDefaults.properties.size() == 2) {
        CHECK_EQ(httpDefaults.properties.at(0).first.toStdString(), "ROOTURL");
        CHECK(httpDefaults.properties.at(0).second.isEmpty());
        CHECK_EQ(httpDefaults.properties.at(1).first.toStdString(), "REUSE");
        CHECK_EQ(httpDefaults.properties.at(1).second.toStdString(), "DontUse");
    }
    ObjectForm httpForm;
    httpForm.properties.append({QStringLiteral("ROOTURL"), QStringLiteral("api")});
    http.setValues(httpForm);
    CHECK_EQ(http.form().properties.at(0).second.toStdString(), "api");
}

/// WS-ссылка, WebSocket-клиент, сервис интеграции и стиль: диалоги строятся по
/// реестру, у стиля настраиваемых свойств нет, у клиента три текстовых поля и
/// именованная аутентификация ОС (ADR-0111).
V8_TEST(object_dialog_ws_and_style_kinds) {
    ObjectDialog ws(QStringLiteral("WSReference"));
    CHECK_EQ(ws.windowTitle().toStdString(), "WS-ссылка");
    const ObjectForm wsDefaults = ws.form();
    CHECK_EQ(wsDefaults.properties.size(), 1);
    if (wsDefaults.properties.size() == 1) {
        CHECK_EQ(wsDefaults.properties.at(0).first.toStdString(), "LOCATIONURL");
        CHECK(wsDefaults.properties.at(0).second.isEmpty());
    }
    ObjectForm wsForm;
    wsForm.properties.append(
        {QStringLiteral("LOCATIONURL"), QStringLiteral("http://example.org/ws?wsdl")});
    ws.setValues(wsForm);
    CHECK_EQ(ws.form().properties.at(0).second.toStdString(),
             "http://example.org/ws?wsdl");

    ObjectDialog socket(QStringLiteral("WebSocketClient"));
    CHECK_EQ(socket.windowTitle().toStdString(), "WebSocket-клиент");
    const ObjectForm socketDefaults = socket.form();
    CHECK_EQ(socketDefaults.properties.size(), 4);
    if (socketDefaults.properties.size() == 4) {
        CHECK_EQ(socketDefaults.properties.at(0).first.toStdString(), "URL");
        CHECK_EQ(socketDefaults.properties.at(1).first.toStdString(), "USER");
        CHECK_EQ(socketDefaults.properties.at(2).first.toStdString(), "PASSWORD");
        CHECK_EQ(socketDefaults.properties.at(3).first.toStdString(), "OSAUTH");
        // Именованное значение показывается именем, а не числом платформы.
        CHECK_EQ(socketDefaults.properties.at(3).second.toStdString(), "false");
    }
    ObjectForm socketForm;
    socketForm.properties.append({QStringLiteral("URL"), QStringLiteral("ws://example.org/ws")});
    socketForm.properties.append({QStringLiteral("USER"), QStringLiteral("Пользователь")});
    socketForm.properties.append({QStringLiteral("PASSWORD"), QStringLiteral("Пароль")});
    socketForm.properties.append({QStringLiteral("OSAUTH"), QStringLiteral("1")});
    socket.setValues(socketForm);
    const ObjectForm socketResult = socket.form();
    CHECK_EQ(socketResult.properties.at(0).second.toStdString(), "ws://example.org/ws");
    // Число платформы выбирает то же значение, что и имя: 1 — true.
    CHECK_EQ(socketResult.properties.at(3).second.toStdString(), "true");

    ObjectDialog service(QStringLiteral("IntegrationService"));
    CHECK_EQ(service.windowTitle().toStdString(), "Сервис интеграции");
    const ObjectForm serviceDefaults = service.form();
    CHECK_EQ(serviceDefaults.properties.size(), 1);
    if (serviceDefaults.properties.size() == 1) {
        CHECK_EQ(serviceDefaults.properties.at(0).first.toStdString(), "ADDRESS");
        CHECK(serviceDefaults.properties.at(0).second.isEmpty());
    }

    ObjectDialog style(QStringLiteral("Style"));
    CHECK_EQ(style.windowTitle().toStdString(), "Стиль");
    CHECK(style.form().properties.isEmpty());
}


/// Значения перечисления: таблица в диалоге, порядок строк — порядок описателя,
/// UUID переживает заполнение и чтение, пустая заготовка в форму не попадает
/// (ADR-0112).
V8_TEST(object_dialog_enum_values) {
    ObjectDialog dialog(QStringLiteral("Enum"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Перечисление");
    auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("valuesTable"));
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    CHECK_EQ(table->rowCount(), 0);

    ObjectForm form;
    form.name = QStringLiteral("Стадии");
    ObjectFormValue first;
    first.uuid = QStringLiteral("11111111-1111-4111-8111-111111111111");
    first.name = QStringLiteral("Новая");
    first.synonym = QStringLiteral("Новая стадия");
    first.comment = QStringLiteral("комментарий");
    ObjectFormValue second;
    second.name = QStringLiteral("Закрыта");
    form.values = {first, second};
    dialog.setValues(form);
    CHECK_EQ(table->rowCount(), 2);
    const ObjectForm result = dialog.form();
    CHECK_EQ(result.values.size(), 2);
    if (result.values.size() == 2) {
        CHECK_EQ(result.values.at(0).uuid.toStdString(),
                 "11111111-1111-4111-8111-111111111111");
        CHECK_EQ(result.values.at(0).name.toStdString(), "Новая");
        CHECK_EQ(result.values.at(0).synonym.toStdString(), "Новая стадия");
        CHECK_EQ(result.values.at(0).comment.toStdString(), "комментарий");
        CHECK_EQ(result.values.at(1).name.toStdString(), "Закрыта");
        CHECK(result.values.at(1).uuid.isEmpty());
    }
    // «Добавить» даёт пустую заготовку, которую форма отбрасывает.
    auto* add = dialog.findChild<QPushButton*>(QStringLiteral("addValueButton"));
    CHECK(add != nullptr);
    if (add != nullptr) {
        add->click();
    }
    CHECK_EQ(table->rowCount(), 3);
    CHECK_EQ(dialog.form().values.size(), 2);
    table->item(2, 0)->setText(QStringLiteral("Отменена"));
    CHECK_EQ(dialog.form().values.size(), 3);
    // «Вверх» и «Удалить» правят порядок и состав списка.
    auto* up = dialog.findChild<QPushButton*>(QStringLiteral("upValueButton"));
    CHECK(up != nullptr);
    table->setCurrentCell(2, 0);
    if (up != nullptr) {
        up->click();
    }
    CHECK_EQ(dialog.form().values.at(1).name.toStdString(), "Отменена");
    auto* remove = dialog.findChild<QPushButton*>(QStringLiteral("removeValueButton"));
    CHECK(remove != nullptr);
    table->setCurrentCell(0, 0);
    if (remove != nullptr) {
        remove->click();
    }
    CHECK_EQ(dialog.form().values.size(), 2);
    CHECK_EQ(dialog.form().values.at(0).name.toStdString(), "Отменена");

    // У вида без коллекции значений таблицы нет.
    ObjectDialog plain(QStringLiteral("CommandGroup"));
    CHECK(plain.findChild<QTableWidget*>(QStringLiteral("valuesTable")) == nullptr);
}

/// Документ — первый вид с физической таблицей: в диалоге нет ни настраиваемых
/// свойств, ни таблицы значений, только общие поля (ADR-0113).
V8_TEST(object_dialog_document) {
    ObjectDialog dialog(QStringLiteral("Document"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Документ");
    CHECK(dialog.form().properties.isEmpty());
    CHECK(dialog.form().values.isEmpty());
    CHECK(dialog.findChild<QTableWidget*>(QStringLiteral("valuesTable")) == nullptr);

    ObjectForm form;
    form.name = QStringLiteral("Заказ");
    form.synonym = QStringLiteral("Заказ покупателя");
    form.comment = QStringLiteral("комментарий");
    dialog.setValues(form);
    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Заказ");
    CHECK_EQ(result.synonym.toStdString(), "Заказ покупателя");
    CHECK_EQ(result.comment.toStdString(), "комментарий");
    CHECK(result.properties.isEmpty());

    // Реестр знает вид по русскому названию ветки дерева.
    const v8::metadata::ObjectKindInfo* kind = v8::metadata::findObjectKind(u"Документы");
    CHECK(kind != nullptr);
    if (kind != nullptr) {
        CHECK_EQ(kind->id, u"Document");
        CHECK(kind->createsTables);
    }
}

/// Журнал документов: два настраиваемых свойства — стандартные команды (список
/// имён) и регистрируемые документы (список путей), поэтому диалог строится по
/// реестру без отдельного кода (ADR-0114).
V8_TEST(object_dialog_document_journal) {
    ObjectDialog dialog(QStringLiteral("DocumentJournal"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Журнал документов");
    const ObjectForm defaults = dialog.form();
    CHECK_EQ(defaults.properties.size(), 2);
    CHECK_EQ(defaults.properties.at(0).first.toStdString(), "STANDARDCOMMANDS");
    CHECK_EQ(defaults.properties.at(0).second.toStdString(), "true");
    CHECK_EQ(defaults.properties.at(1).first.toStdString(), "DOCUMENTS");
    // Подсказка поля документов предлагает путь документа.
    bool hinted = false;
    for (const QLineEdit* edit : dialog.findChildren<QLineEdit*>()) {
        if (edit->placeholderText().contains(QStringLiteral("Document"))) {
            hinted = true;
        }
    }
    CHECK(hinted);
    CHECK(dialog.findChild<QTableWidget*>(QStringLiteral("valuesTable")) == nullptr);

    ObjectForm form;
    form.name = QStringLiteral("ЖурналПродаж");
    form.synonym = QStringLiteral("Журнал продаж");
    form.comment = QStringLiteral("комментарий");
    form.properties.append({QStringLiteral("STANDARDCOMMANDS"), QStringLiteral("false")});
    form.properties.append(
        {QStringLiteral("DOCUMENTS"), QStringLiteral("Document.Заказ; Document.Оплата")});
    dialog.setValues(form);
    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "ЖурналПродаж");
    CHECK_EQ(result.properties.size(), 2);
    CHECK_EQ(result.properties.at(0).second.toStdString(), "false");
    CHECK_EQ(result.properties.at(1).second.toStdString(), "Document.Заказ; Document.Оплата");

    const v8::metadata::ObjectKindInfo* kind =
        v8::metadata::findObjectKind(u"Журналы документов");
    CHECK(kind != nullptr);
    if (kind != nullptr) {
        CHECK_EQ(kind->id, u"DocumentJournal");
        CHECK(kind->createsTables);
    }
    const auto properties = v8::metadata::objectKindProperties(u"DocumentJournal");
    CHECK_EQ(properties.size(), 2u);
    for (const v8::metadata::ObjectPropertyInfo& property : properties) {
        if (property.key == u"DOCUMENTS") {
            CHECK(property.required);
            CHECK(property.kind == v8::metadata::ObjectPropertyKind::ReferenceList);
        }
    }
}

/// Диалог регистра накопления: список документов-регистраторов и поля
/// переживают заполнение и чтение (ADR-0119).
V8_TEST(accumulation_register_dialog_fields) {
    AccumulationRegisterDialog dialog;
    dialog.setDocuments(
        {QStringLiteral("Регистратор"), QStringLiteral("Другой")});
    AccumulationRegisterForm form;
    form.name = QStringLiteral("Накопитель");
    form.kind = QStringLiteral("Turnovers");
    form.recorder = QStringLiteral("Другой");
    form.fields = {{QStringLiteral("Dimension"), QStringLiteral("Товар"),
                    QStringLiteral("Catalog.Товары")},
                   {QStringLiteral("Resource"), QStringLiteral("Сумма"),
                    QStringLiteral("Число(15,2)")}};
    dialog.setValues(form);
    const AccumulationRegisterForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Накопитель");
    CHECK_EQ(result.kind.toStdString(), "Turnovers");
    CHECK_EQ(result.recorder.toStdString(), "Другой");
    CHECK_EQ(result.fields.size(), 2);
    if (result.fields.size() == 2) {
        CHECK_EQ(result.fields.at(0).name.toStdString(), "Товар");
        CHECK_EQ(result.fields.at(0).type.toStdString(), "Catalog.Товары");
        CHECK_EQ(result.fields.at(1).name.toStdString(), "Сумма");
        CHECK_EQ(result.fields.at(1).type.toStdString(), "Число(15,2)");
    }
    // По умолчанию диалог предлагает ресурс: без него платформа регистр не
    // принимает.
    AccumulationRegisterDialog fresh;
    const AccumulationRegisterForm defaults = fresh.form();
    CHECK_EQ(defaults.fields.size(), 1);
    if (!defaults.fields.isEmpty()) {
        CHECK_EQ(defaults.fields.at(0).kind.toStdString(), "Resource");
    }
}
