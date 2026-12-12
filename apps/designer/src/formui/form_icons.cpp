#include "form_icons.h"

#include "form_style.h"

#include <QFont>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPolygonF>
#include <QString>
#include <QtMath>

#include <algorithm>

namespace v8::formui {

namespace {

/// Монохромные пиктограммы команд рисуются вторичным цветом текста гаммы,
/// поэтому не выбиваются из подписи.  Смысловые цвета (создать, изменить,
/// удалить) остаются своими: это не текст, а команда.
const QColor kPrinter(210, 210, 210);

} // namespace

void paintGlyph(QPainter& painter, Glyph glyph, const QRectF& rect) {
    if (glyph == Glyph::None || rect.isEmpty()) {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QPointF c = rect.center();
    const double s = rect.width();
    const double stroke = std::max(1.2, s * 0.08);

    switch (glyph) {
    case Glyph::Create:
    case Glyph::CreateBasedOn: {
        // Зелёный круг с белым плюсом — команда «Создать» в 1С.
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kGreen);
        painter.drawEllipse(rect);
        const QPen plus(Qt::white, stroke, Qt::SolidLine, Qt::RoundCap);
        painter.setPen(plus);
        painter.drawLine(QPointF(c.x() - s * 0.22, c.y()), QPointF(c.x() + s * 0.22, c.y()));
        painter.drawLine(QPointF(c.x(), c.y() - s * 0.22), QPointF(c.x(), c.y() + s * 0.22));
        if (glyph == Glyph::CreateBasedOn) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(style::kGreen);
            painter.drawEllipse(QPointF(rect.right() - 2.0, rect.top() + 2.0), 3.5, 3.5);
            painter.setPen(QPen(Qt::white, 1.2));
            painter.drawLine(QPointF(rect.right() - 4.5, rect.top() + 2.0),
                             QPointF(rect.right() + 0.5, rect.top() + 2.0));
            painter.drawLine(QPointF(rect.right() - 2.0, rect.top() - 0.5),
                             QPointF(rect.right() - 2.0, rect.top() + 4.5));
        }
        break;
    }
    case Glyph::Copy: {
        const QRectF sheet(rect.left() + s * 0.18, rect.top() + s * 0.08, s * 0.5, s * 0.62);
        painter.setPen(QPen(QColor(90, 110, 130), stroke));
        painter.setBrush(Qt::white);
        painter.drawRect(sheet);
        QPolygonF fold;
        fold << QPointF(sheet.right(), sheet.top())
             << QPointF(sheet.right(), sheet.top() + s * 0.16)
             << QPointF(sheet.right() - s * 0.16, sheet.top());
        painter.setBrush(QColor(205, 215, 225));
        painter.drawPolygon(fold);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(160, 160, 160), std::max(0.8, stroke * 0.7)));
        for (int i = 0; i < 3; ++i) {
            const double y = sheet.top() + s * (0.24 + i * 0.12);
            painter.drawLine(QPointF(sheet.left() + s * 0.08, y),
                             QPointF(sheet.right() - s * 0.12, y));
        }
        const QPointF plus(rect.right() - s * 0.24, rect.bottom() - s * 0.24);
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kGreen);
        painter.drawEllipse(plus, s * 0.25, s * 0.25);
        painter.setPen(QPen(Qt::white, stroke, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(plus.x() - s * 0.12, plus.y()),
                         QPointF(plus.x() + s * 0.12, plus.y()));
        painter.drawLine(QPointF(plus.x(), plus.y() - s * 0.12),
                         QPointF(plus.x(), plus.y() + s * 0.12));
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::Change: {
        // Оранжевый карандаш — «Изменить».
        painter.setPen(QPen(QColor(245, 145, 30), stroke, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(rect.left() + s * 0.2, rect.bottom() - s * 0.2),
                         QPointF(rect.right() - s * 0.2, rect.top() + s * 0.2));
        painter.setPen(QPen(QColor(90, 90, 90), stroke * 0.8));
        painter.drawLine(QPointF(rect.left() + s * 0.18, rect.bottom() - s * 0.18),
                         QPointF(rect.left() + s * 0.35, rect.bottom() - s * 0.35));
        break;
    }
    case Glyph::Pencil: {
        painter.setPen(QPen(QColor(70, 150, 90), stroke, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(rect.left() + s * 0.2, rect.bottom() - s * 0.2),
                         QPointF(rect.right() - s * 0.2, rect.top() + s * 0.2));
        painter.setPen(QPen(QColor(120, 90, 50), stroke * 0.8));
        painter.drawLine(QPointF(rect.left() + s * 0.18, rect.bottom() - s * 0.18),
                         QPointF(rect.left() + s * 0.32, rect.bottom() - s * 0.32));
        break;
    }
    case Glyph::Print: {
        painter.setPen(QPen(style::kMuted, stroke));
        painter.setBrush(kPrinter);
        const QRectF body(rect.left() + s * 0.12, rect.top() + s * 0.35, s * 0.76, s * 0.42);
        painter.drawRoundedRect(body, 1.5, 1.5);
        painter.setBrush(Qt::white);
        painter.drawRect(QRectF(rect.left() + s * 0.25, rect.top() + s * 0.08, s * 0.5, s * 0.3));
        painter.drawRect(QRectF(rect.left() + s * 0.25, rect.top() + s * 0.62, s * 0.5, s * 0.3));
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::Search: {
        painter.setPen(QPen(style::kMuted, stroke, Qt::SolidLine, Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(c.x() - s * 0.06, c.y() - s * 0.06), s * 0.28, s * 0.28);
        painter.drawLine(QPointF(c.x() + s * 0.16, c.y() + s * 0.16),
                         QPointF(rect.right() - s * 0.12, rect.bottom() - s * 0.12));
        break;
    }
    case Glyph::Filter: {
        // Воронка отбора: широкая горловина сверху и узкий патрубок снизу.
        QPolygonF funnel;
        funnel << QPointF(rect.left() + s * 0.1, rect.top() + s * 0.16)
               << QPointF(rect.right() - s * 0.1, rect.top() + s * 0.16)
               << QPointF(c.x() + s * 0.1, c.y() + s * 0.04)
               << QPointF(c.x() + s * 0.1, rect.bottom() - s * 0.1)
               << QPointF(c.x() - s * 0.1, rect.bottom() - s * 0.1)
               << QPointF(c.x() - s * 0.1, c.y() + s * 0.04);
        painter.setPen(QPen(style::kMuted, std::max(1.0, stroke * 0.9)));
        painter.setBrush(QColor(222, 222, 222));
        painter.drawPolygon(funnel);
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::Save: {
        // Дискета: тёмная шторка сверху и белая этикетка снизу.
        const QRectF body(rect.left() + s * 0.14, rect.top() + s * 0.1, s * 0.72, s * 0.8);
        painter.setPen(QPen(style::kMuted, std::max(1.0, stroke * 0.9)));
        painter.setBrush(QColor(232, 232, 232));
        painter.drawRoundedRect(body, 1.5, 1.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(120, 120, 120));
        painter.drawRect(QRectF(c.x() - s * 0.14, rect.top() + s * 0.1, s * 0.28, s * 0.26));
        painter.setBrush(Qt::white);
        painter.drawRect(QRectF(rect.left() + s * 0.28, c.y() + s * 0.02, s * 0.44, s * 0.28));
        painter.setPen(QPen(QColor(150, 150, 150), 0.9));
        painter.drawLine(QPointF(rect.left() + s * 0.34, c.y() + s * 0.12),
                         QPointF(rect.left() + s * 0.66, c.y() + s * 0.12));
        painter.drawLine(QPointF(rect.left() + s * 0.34, c.y() + s * 0.2),
                         QPointF(rect.left() + s * 0.66, c.y() + s * 0.2));
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::Delete: {
        painter.setPen(QPen(style::kDanger, stroke, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(rect.left() + s * 0.26, rect.top() + s * 0.26),
                         QPointF(rect.right() - s * 0.26, rect.bottom() - s * 0.26));
        painter.drawLine(QPointF(rect.left() + s * 0.26, rect.bottom() - s * 0.26),
                         QPointF(rect.right() - s * 0.26, rect.top() + s * 0.26));
        break;
    }
    case Glyph::Refresh: {
        const QRectF arc(rect.left() + s * 0.14, rect.top() + s * 0.14, s * 0.72, s * 0.72);
        painter.setPen(QPen(style::kMuted, stroke, Qt::SolidLine, Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(arc, 40 * 16, 280 * 16);
        const double radius = arc.width() / 2.0;
        const double angle = qDegreesToRadians(40.0);
        const QPointF end(arc.center().x() + radius * qCos(angle),
                          arc.center().y() - radius * qSin(angle));
        const QPointF tangent(-qSin(angle), -qCos(angle));
        const QPointF normal(qCos(angle), -qSin(angle));
        const QPointF tip = end + tangent * (s * 0.18);
        const QPointF base = end - tangent * (s * 0.04);
        QPolygonF head;
        head << tip << (base + normal * (s * 0.13)) << (base - normal * (s * 0.13));
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kMuted);
        painter.drawPolygon(head);
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::Help: {
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kLink);
        painter.drawEllipse(rect.adjusted(s * 0.08, s * 0.08, -s * 0.08, -s * 0.08));
        painter.setPen(Qt::white);
        QFont font = painter.font();
        font.setBold(true);
        font.setPixelSize(static_cast<int>(s * 0.7));
        painter.setFont(font);
        painter.drawText(rect, Qt::AlignCenter, QStringLiteral("?"));
        break;
    }
    case Glyph::More: {
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kMuted);
        for (int i = 0; i < 3; ++i) {
            painter.drawEllipse(QPointF(c.x() - s * 0.24 + i * s * 0.24, c.y()), s * 0.07,
                                s * 0.07);
        }
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::List: {
        painter.setPen(QPen(style::kMuted, stroke));
        for (int i = 0; i < 3; ++i) {
            const double y = rect.top() + s * (0.25 + i * 0.25);
            painter.drawLine(QPointF(rect.left() + s * 0.35, y),
                             QPointF(rect.right() - s * 0.1, y));
            painter.drawEllipse(QPointF(rect.left() + s * 0.15, y), s * 0.06, s * 0.06);
        }
        break;
    }
    case Glyph::Up:
    case Glyph::Down: {
        const bool up = glyph == Glyph::Up;
        painter.setPen(QPen(style::kMuted, 1.2));
        const double y1 = up ? rect.bottom() - s * 0.2 : rect.top() + s * 0.2;
        const double y2 = up ? rect.top() + s * 0.2 : rect.bottom() - s * 0.2;
        painter.drawLine(QPointF(c.x(), y1), QPointF(c.x(), y2));
        const double head = up ? y2 : y1;
        const double direction = up ? 1.0 : -1.0;
        painter.drawLine(QPointF(c.x(), head),
                         QPointF(c.x() - s * 0.14, head + direction * s * 0.16));
        painter.drawLine(QPointF(c.x(), head),
                         QPointF(c.x() + s * 0.14, head + direction * s * 0.16));
        break;
    }
    case Glyph::Post: {
        // «Провести» — зелёная галочка в круге.
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kGreen);
        painter.drawEllipse(rect.adjusted(s * 0.06, s * 0.06, -s * 0.06, -s * 0.06));
        QPen checkPen(Qt::white, std::max(1.4, stroke), Qt::SolidLine, Qt::RoundCap);
        painter.setPen(checkPen);
        QPainterPath check;
        check.moveTo(rect.left() + s * 0.28, rect.center().y() + s * 0.02);
        check.lineTo(rect.left() + s * 0.44, rect.center().y() + s * 0.18);
        check.lineTo(rect.right() - s * 0.24, rect.top() + s * 0.28);
        painter.drawPath(check);
        break;
    }
    case Glyph::Open: {
        // «Перейти»: стрелка вправо в скобке, как у поля-ссылки 1С.
        painter.setPen(QPen(style::kMuted, std::max(1.0, stroke * 0.9),
                            Qt::SolidLine, Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        const QRectF box(rect.left() + s * 0.12, rect.top() + s * 0.18, s * 0.34, s * 0.28);
        painter.drawLine(box.topLeft(), box.topRight());
        painter.drawLine(box.topLeft(), box.bottomLeft());
        painter.drawLine(box.topLeft(), QPointF(box.left(), box.top() + s * 0.02));
        const QPointF start(rect.left() + s * 0.16, rect.bottom() - s * 0.22);
        const QPointF end(rect.right() - s * 0.18, rect.top() + s * 0.32);
        painter.drawLine(start, end);
        painter.drawLine(end, QPointF(end.x() - s * 0.22, end.y()));
        painter.drawLine(end, QPointF(end.x(), end.y() + s * 0.22));
        break;
    }
    case Glyph::Warning: {
        // «Внимание»: красный круг с белым восклицательным знаком — так 1С
        // рисует проблемное значение поля и декорацию предупреждения.
        painter.setPen(Qt::NoPen);
        painter.setBrush(style::kDanger);
        painter.drawEllipse(rect.adjusted(s * 0.06, s * 0.06, -s * 0.06, -s * 0.06));
        QPen mark(Qt::white, std::max(1.4, stroke), Qt::SolidLine, Qt::RoundCap);
        painter.setPen(mark);
        painter.drawLine(QPointF(c.x(), rect.top() + s * 0.28),
                         QPointF(c.x(), rect.bottom() - s * 0.34));
        painter.drawPoint(QPointF(c.x(), rect.bottom() - s * 0.2));
        break;
    }
    case Glyph::Edo: {
        // «ЭДО» у платформы — документ с двумя стрелками обмена: подпись
        // группы в записи формы есть, а картинки нет, клиент рисует её сам
        // (ADR-0163).  Лист документа с линиями текста, слева и справа от
        // него стрелки в разные стороны.
        painter.setPen(QPen(style::kMuted, std::max(1.0, stroke * 0.9)));
        painter.setBrush(Qt::white);
        const QRectF sheet(rect.left() + s * 0.3, rect.top() + s * 0.12, s * 0.4, s * 0.76);
        painter.drawRect(sheet);
        painter.setPen(QPen(QColor(150, 150, 150), 0.9));
        for (int i = 0; i < 3; ++i) {
            const double y = sheet.top() + s * (0.24 + i * 0.19);
            painter.drawLine(QPointF(sheet.left() + s * 0.08, y),
                             QPointF(sheet.right() - s * 0.08, y));
        }
        painter.setPen(QPen(style::kMuted, std::max(1.0, stroke * 0.9),
                            Qt::SolidLine, Qt::RoundCap));
        // Стрелка влево — от листа к левой кромке, стрелка вправо — от листа к
        // правой: 1С так изображает обмен документами.
        const double leftY = rect.top() + s * 0.34;
        painter.drawLine(QPointF(sheet.left(), leftY), QPointF(rect.left() + s * 0.06, leftY));
        painter.drawLine(QPointF(rect.left() + s * 0.06, leftY),
                         QPointF(rect.left() + s * 0.2, leftY - s * 0.13));
        painter.drawLine(QPointF(rect.left() + s * 0.06, leftY),
                         QPointF(rect.left() + s * 0.2, leftY + s * 0.13));
        const double rightY = rect.top() + s * 0.66;
        painter.drawLine(QPointF(sheet.right(), rightY),
                         QPointF(rect.right() - s * 0.06, rightY));
        painter.drawLine(QPointF(rect.right() - s * 0.06, rightY),
                         QPointF(rect.right() - s * 0.2, rightY - s * 0.13));
        painter.drawLine(QPointF(rect.right() - s * 0.06, rightY),
                         QPointF(rect.right() - s * 0.2, rightY + s * 0.13));
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::AdditionalInfo: {
        // «Дополнительные сведения» — синий список: рамка с четырьмя
        // полосками строк, как в меню «Еще» клиента 8.3.27 (ADR-0204).
        const QRectF frame(rect.left() + s * 0.2, rect.top() + s * 0.08, s * 0.6, s * 0.84);
        painter.setPen(QPen(QColor(120, 150, 190), std::max(1.0, stroke * 0.9)));
        painter.setBrush(QColor(225, 235, 245));
        painter.drawRoundedRect(frame, 1.5, 1.5);
        painter.setPen(QPen(QColor(150, 175, 205), std::max(1.4, stroke)));
        for (int i = 0; i < 4; ++i) {
            const double y = frame.top() + s * (0.22 + i * 0.19);
            painter.drawLine(QPointF(frame.left() + s * 0.08, y),
                             QPointF(frame.right() - s * 0.08, y));
        }
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::Organizer: {
        // «Органайзер» — жёлтая записка с часами: у клиента группа раскрывает
        // «Напомнить…» и «Создать заметку» (ADR-0204).
        const QRectF sheet(rect.left() + s * 0.12, rect.top() + s * 0.12, s * 0.56, s * 0.72);
        painter.setPen(QPen(QColor(180, 150, 90), std::max(1.0, stroke * 0.9)));
        painter.setBrush(QColor(245, 226, 160));
        painter.drawRect(sheet);
        painter.setPen(QPen(QColor(190, 165, 110), 0.9));
        for (int i = 0; i < 2; ++i) {
            const double y = sheet.top() + s * (0.28 + i * 0.22);
            painter.drawLine(QPointF(sheet.left() + s * 0.1, y),
                             QPointF(sheet.right() - s * 0.1, y));
        }
        // Часы в правом нижнем углу: белый циферблат в синем ободе.
        const QPointF clock(rect.right() - s * 0.24, rect.bottom() - s * 0.24);
        const double clockRadius = s * 0.24;
        painter.setPen(QPen(QColor(90, 120, 160), 0.9));
        painter.setBrush(Qt::white);
        painter.drawEllipse(clock, clockRadius, clockRadius);
        painter.setPen(QPen(QColor(60, 90, 130), 1.0));
        painter.drawLine(clock, QPointF(clock.x(), clock.y() - clockRadius * 0.55));
        painter.drawLine(clock, QPointF(clock.x() + clockRadius * 0.45, clock.y()));
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case Glyph::SortAsc:
    case Glyph::SortDesc: {
        // «Сортировать по возрастанию/убыванию» — буква со стрелкой вниз: у
        // клиента 8.3.27 так нарисованы обе стандартные команды панели таблицы
        // (ADR-0213).
        const QColor ink(70, 110, 160);
        QFont font = painter.font();
        font.setPixelSize(std::max(6, int(std::lround(s * 0.5))));
        font.setWeight(QFont::DemiBold);
        painter.setFont(font);
        painter.setPen(ink);
        painter.drawText(QRectF(rect.left() + s * 0.04, rect.top() - s * 0.02, s * 0.56,
                                s * 0.66),
                         Qt::AlignCenter,
                         glyph == Glyph::SortAsc ? QStringLiteral("А") : QStringLiteral("Я"));
        const QPointF tip(rect.right() - s * 0.2, rect.bottom() - s * 0.06);
        QPolygonF shaftArrow;
        shaftArrow << QPointF(tip.x(), tip.y())
                   << QPointF(tip.x() - s * 0.16, tip.y() - s * 0.22)
                   << QPointF(tip.x() + s * 0.16, tip.y() - s * 0.22);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawPolygon(shaftArrow);
        break;
    }
    case Glyph::None:
        break;
    }
    painter.restore();
}

StandardSubmenu standardSubmenuLook(const QString& title) {
    // Подписи стандартных групп задаёт платформа, а не конфигурация: в
    // русской локали это «Создать на основании», «Печать», «Отчеты»,
    // «Заполнение».  Их картинки — тоже платформенные: у «Отчетов» это
    // список, у «Заполнения» зелёный плюс, у «Печати» принтер, а «Создать на
    // основании» 1С рисует подписью без пиктограммы.  Запись формы хранит
    // снимок автозаполнения прежней версии платформы (документ с диаграммой,
    // синяя стрелка) и этому виду не соответствует, поэтому для стандартных
    // групп он не используется.
    StandardSubmenu look;
    const QString caption = title.trimmed();
    if (caption == QStringLiteral("Создать на основании")) {
        // В окне платформы 8.3.27 это документ с зелёным плюсом и стрелкой, а
        // не подпись: запись формы объявляет `Representation=Picture`, у
        // клиента кнопка занимает 472…513 (42 px).  Прежнее решение «подписью»
        // было снято с собственного превью (ADR-0148, ADR-0207).
        look.known = true;
        look.glyph = Glyph::CreateBasedOn;
    } else if (caption == QStringLiteral("Отчеты") || caption == QStringLiteral("Отчёты")) {
        // Представление «Отчетов» задаёт запись формы: в форме документа она
        // объявляет `PictureAndText`, и у клиента кнопка занимает 770…861
        // (92 px, пиктограмма с подписью и стрелкой), в форме списка —
        // `Picture`, и там она 42 px со стрелкой (ADR-0204, ADR-0207).
        // Пиктограмма — картинка записи (`CommonPicture.Отчеты`).
        look.known = true;
        look.glyph = Glyph::List;
        look.useRecordPicture = true;
        look.extraGapBefore = 0;
    } else if (caption == QStringLiteral("ЭДО")) {
        // У «ЭДО» в записи формы картинки нет вовсе, а клиент рисует документ
        // со стрелками: пиктограмму даёт платформа, признак группы —
        // подпись «ЭДО» и меню электронного документооборота (ADR-0163).
        look.known = true;
        look.glyph = Glyph::Edo;
        // 20 px от «Дополнительных сведений» (563 → 584), а до «Печати» —
        // обычные 9 (660 → 670): «Печать» платформа ставит в ту же полосу
        // (ADR-0204, ADR-0207).
        look.extraGapBefore = 11;
    } else if (caption == QStringLiteral("Заполнение") ||
               caption == QStringLiteral("Заполнить")) {
        // Подпись группы зависит от версии платформы, которая писала форму:
        // в двоичной форме 8.3.27 это «Заполнение», в XML-выгрузке БП —
        // «Заполнить».  Тага `Representation` у неё нет, но платформа рисует
        // её пиктограммой записи (`CommonPicture.ЗаполнитьФорму` — документ с
        // часами) без подписи и со стрелкой: у клиента 871…912 (42 px,
        // ADR-0207).
        look.known = true;
        look.glyph = Glyph::Create;
        look.useRecordPicture = true;
        look.pictureOnly = true;
    } else if (caption == QStringLiteral("Печать")) {
        look.known = true;
        look.glyph = Glyph::Print;
    }
    return look;
}

std::vector<StandardPanelCommand> standardPanelLeadingCommands(bool globalGroupDeclared) {
    // Замер окна 8.3.27 при 100 % по форме списка авансовых отчетов (окно
    // 1400×900): «Создать» 224…300 (77 px, подписью), «Скопировать» 310…339
    // (30 px, документ с зелёным плюсом), затем объявленные кнопки формы;
    // «Дополнительные сведения» 411…440 (30 px, синий список) стоят после
    // «Создать на основании» — то есть на месте объявленной группы глобальных
    // команд.  У формы списка расходных ордеров такой группы нет, и те же
    // «Дополнительные сведения» встают сразу после «Скопировать» (ADR-0204).
    std::vector<StandardPanelCommand> result;
    StandardPanelCommand create;
    create.title = QStringLiteral("Создать");
    create.textOnly = true;
    create.width = 77;
    result.push_back(create);
    StandardPanelCommand copy;
    copy.title = QStringLiteral("Скопировать");
    copy.glyph = Glyph::Copy;
    copy.width = 30;
    result.push_back(copy);
    if (!globalGroupDeclared) {
        result.push_back(standardPanelGlobalCommand());
    }
    return result;
}

StandardPanelCommand standardPanelGlobalCommand() {
    StandardPanelCommand command;
    command.title = QStringLiteral("Дополнительные сведения");
    command.glyph = Glyph::AdditionalInfo;
    command.width = 30;
    return command;
}

StandardPanelCommand standardPanelTrailingCommand() {
    // «Органайзер» у клиента — последняя стандартная кнопка перед строкой
    // поиска: 698…739 (42 px), пиктограмма с раскрывающимся меню (ADR-0204).
    StandardPanelCommand command;
    command.title = QStringLiteral("Органайзер");
    command.glyph = Glyph::Organizer;
    command.popup = true;
    command.width = 42;
    return command;
}

QPixmap glyphPixmap(Glyph glyph, int size) {
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    if (glyph == Glyph::None) {
        return pixmap;
    }
    QPainter painter(&pixmap);
    paintGlyph(painter, glyph, QRectF(0, 0, size, size));
    painter.end();
    return pixmap;
}

} // namespace v8::formui
