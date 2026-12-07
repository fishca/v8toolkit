#include <QRegularExpression>
#include <QString>

#include "shell/build_info.h"
#include "v8/base/version.h"
#include "v8_build_stamp.h"

#include "test_framework.h"

namespace {

QString versionText() {
    return QString::fromLatin1(v8::base::kVersion.data(),
                               static_cast<int>(v8::base::kVersion.size()));
}

} // namespace

V8_TEST(build_info_stamp_names_the_build) {
    // Подпись нужна разбору снимков экрана: «сборка 07.12.2026 23:40 · 5fca654».
    // Она обязана быть, иначе старый exe из соседнего каталога сборки выглядит
    // как «исправление не работает» (ADR-0128).
    const QString stamp = v8::shell::buildStamp();
    CHECK(stamp.startsWith(QStringLiteral("сборка ")));
    const QRegularExpression pattern(
        QStringLiteral("^сборка \\d{2}\\.\\d{2}\\.\\d{4} \\d{2}:\\d{2}( · [0-9a-f]{7})?$"));
    CHECK(pattern.match(stamp).hasMatch());

    // Время и SHA берутся из заголовка, сгенерированного при настройке сборки, а
    // не из времени запуска: иначе подпись не отличала бы сборки между собой.
    CHECK(stamp.contains(QString::fromLatin1(v8::shell::build::kMoment)));
    const QString commit = QString::fromLatin1(v8::shell::build::kCommit);
    if (!commit.isEmpty()) {
        CHECK(stamp.endsWith(commit));
    }
}

V8_TEST(build_info_line_has_version_and_stamp) {
    const QString line = v8::shell::buildInfoLine();
    CHECK(line.startsWith(versionText() + QStringLiteral(" · ")));
    CHECK(line.endsWith(v8::shell::buildStamp()));
}

V8_TEST(build_info_tag_fits_window_title) {
    // Заголовок окна короткий: в нём только SHA (или время, если сборка без
    // git).  Рамка окна есть на каждом снимке экрана, поэтому метка в заголовке
    // отвечает «та ли это копия exe» раньше, чем пользователь откроет
    // «О программе» (ADR-0128).
    const QString tag = v8::shell::buildTag();
    CHECK(!tag.isEmpty());
    CHECK(!tag.contains(QLatin1Char('\n')));
    const QString commit = QString::fromLatin1(v8::shell::build::kCommit);
    if (commit.isEmpty()) {
        CHECK(tag == QString::fromLatin1(v8::shell::build::kMoment));
    } else {
        CHECK(tag == commit);
    }
}
