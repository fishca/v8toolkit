#include "shell/build_info.h"

#include "v8/base/version.h"
#include "v8_build_stamp.h"

namespace v8::shell {

QString buildStamp() {
    const QString moment = QString::fromLatin1(build::kMoment);
    const QString commit = QString::fromLatin1(build::kCommit);
    if (commit.isEmpty()) {
        // Сборка без git: показываем только время, а не пустое место после
        // разделителя.
        return QStringLiteral("сборка %1").arg(moment);
    }
    return QStringLiteral("сборка %1 · %2").arg(moment, commit);
}

QString buildTag() {
    const QString commit = QString::fromLatin1(build::kCommit);
    return commit.isEmpty() ? QString::fromLatin1(build::kMoment) : commit;
}

QString buildInfoLine() {
    const QString version =
        QString::fromLatin1(v8::base::kVersion.data(), static_cast<int>(v8::base::kVersion.size()));
    return QStringLiteral("%1 · %2").arg(version, buildStamp());
}

} // namespace v8::shell
