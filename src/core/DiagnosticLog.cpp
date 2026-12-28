#include "DiagnosticLog.h"
#include "SessionLifecycle.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLockFile>
#include <QMetaEnum>
#include <QSettings>
#include <QStandardPaths>

namespace {
template<typename T>
QString nameOf(T value)
{
    return QString::fromLatin1(QMetaEnum::fromType<T>().valueToKey(static_cast<int>(value)));
}
}

DiagnosticLog::DiagnosticLog(QString path, Level level, qint64 maxBytes)
    : m_path(std::move(path)), m_level(level), m_maxBytes(maxBytes) {}

QString DiagnosticLog::defaultPath()
{
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return root.isEmpty() ? QString() : root + "/logs/most.jsonl";
}

DiagnosticLog::Level DiagnosticLog::configuredLevel()
{
    const auto setting = QSettings().value("diagnostics/level", "Info").toByteArray();
    const int value = QMetaEnum::fromType<Level>().keyToValue(setting.constData());
    return value < 0 ? Level::Off : static_cast<Level>(value);
}

void DiagnosticLog::record(Event event)
{
    const bool error = event == Event::DatabaseOpenFailed || event == Event::CredentialUnavailable;
    QJsonObject fields{{"event", nameOf(event)}};
    if (event == Event::Started)
        fields.insert("version", QCoreApplication::applicationVersion());
    write(error ? Level::Error : Level::Info, fields);
}

void DiagnosticLog::record(Control event, const QUuid &sessionId)
{
    QJsonObject fields{{"event", nameOf(event)}};
    if (!sessionId.isNull())
        fields.insert("session_id", sessionId.toString(QUuid::WithoutBraces));
    write(Level::Info, fields);
}

void DiagnosticLog::record(const SessionLifecycle &session)
{
    using enum SessionLifecycle::State;
    const auto state = session.state();
    Level level = Level::Info;
    if (state == Failed)
        level = Level::Error;
    else if (state == Created || state == Authenticating || state == Closing)
        level = Level::Debug;

    // Free-form failure details and owner IDs can contain credentials.
    QJsonObject fields{
        {"event", "SessionState"},
        {"session_id", session.id().toString(QUuid::WithoutBraces)},
        {"state", nameOf(state)},
        {"owner_kind", session.owner().kind == SessionOwner::Kind::Agent ? "agent" : "human"},
        {"duration_ms", session.durationMs()}
    };
    if (state == Failed)
        fields.insert("error_code", nameOf(session.failure().code));
    write(level, fields);
}

void DiagnosticLog::write(Level severity, QJsonObject fields)
{
    if (severity > m_level)
        return;
    fields.insert("timestamp", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    fields.insert("level", nameOf(severity));
    if (!append(QJsonDocument(fields).toJson(QJsonDocument::Compact) + '\n'))
        emit writeFailed();
}

bool DiagnosticLog::append(const QByteArray &line) const
{
    if (m_path.isEmpty() || line.size() > m_maxBytes)
        return false;
    const QFileInfo target(m_path);
    if (!QDir().mkpath(target.absolutePath()))
        return false;

    // Never stall the UI waiting for another instance to release a log file.
    QLockFile lock(m_path + ".lock");
    if (!lock.tryLock(0) || target.isSymLink() || (target.exists() && !target.isFile()))
        return false;

    if (target.size() + line.size() > m_maxBytes) {
        const auto backup = [this](int n) {
            return n == 0 ? m_path : m_path + "." + QString::number(n);
        };
        for (int n = 3; n > 0; --n) {
            const QString from = backup(n - 1);
            const QString to = backup(n);
            if (QFileInfo(from).isSymLink() || QFileInfo(to).isSymLink())
                return false;
            if (n == 3 && QFile::exists(to) && !QFile::remove(to))
                return false;
            if (QFile::exists(from) && !QFile::rename(from, to))
                return false;
        }
    }

    QFile file(m_path);
    const auto permissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append, permissions))
        return false;
#ifdef Q_OS_UNIX
    if (!file.setPermissions(permissions))
        return false;
#endif
    return file.write(line) == line.size() && file.flush();
}
