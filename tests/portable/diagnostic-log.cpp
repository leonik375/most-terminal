#include "core/DiagnosticLog.h"
#include "core/SessionLifecycle.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>

static QList<QJsonObject> readLog(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Missing log");
#ifdef Q_OS_UNIX
    if (file.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther))
        qFatal("Log is accessible to other users");
#endif
    QList<QJsonObject> entries;
    while (!file.atEnd()) {
        auto line = file.readLine();
        const auto row = QJsonDocument::fromJson(line).object();
        if (row.isEmpty() || line.contains("SECRET") || !line.endsWith('\n')
            || !QDateTime::fromString(row["timestamp"].toString(), Qt::ISODateWithMs).isValid())
            qFatal("Malformed or sensitive log record");
        entries.append(row);
    }
    return entries;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setOrganizationName("most-test");
    QTemporaryDir dir;
    if (!dir.isValid())
        qFatal("No temporary directory");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

    using Level = DiagnosticLog::Level;
    using Event = DiagnosticLog::Event;
    using State = SessionLifecycle::State;
    if (DiagnosticLog::configuredLevel() != Level::Info)
        qFatal("Expected Info by default");
    QSettings().setValue("diagnostics/level", "Off");
    const auto path = dir.filePath("logs/test.jsonl");
    DiagnosticLog log(path, DiagnosticLog::configuredLevel());
    log.record(Event::CredentialUnavailable);
    if (QFile::exists(path))
        qFatal("Off created a log");
    log.setLevel(Level::Error);
    log.record(Event::Started);
    SessionLifecycle session({SessionOwner::Kind::Agent, "SECRET-agent"});
    session.advance(State::Connecting);
    log.record(session);
    session.advance(State::Authenticating);
    session.fail(SessionLifecycle::Error::Authentication, "SECRET-password\nSECRET-token");
    log.record(session);
    auto entries = readLog(path);
    if (entries.size() != 1 || entries.first()["level"] != "Error"
        || entries.first()["owner_kind"] != "agent" || entries.first()["error_code"] != "Authentication"
        || entries.first()["session_id"] != session.id().toString(QUuid::WithoutBraces))
        qFatal("Incorrect failure record or log filtering");

    SessionLifecycle other;
    log.setLevel(Level::Info);
    log.record(other);
    log.record(Event::Started);
    log.setLevel(Level::Debug);
    log.record(other);
    entries = readLog(path);
    if (entries.size() != 3 || entries[1]["event"] != "Started" || entries[2]["state"] != "Created")
        qFatal("Changing levels did not affect subsequent events");

    const auto rotated = dir.filePath("rotate.jsonl");
    DiagnosticLog small(rotated, Level::Debug, 300);
    QList<QString> ids;
    for (int i = 0; i < 7; ++i) {
        SessionLifecycle item;
        ids.prepend(item.id().toString(QUuid::WithoutBraces));
        small.record(item);
    }
    for (int i = 0; i <= 3; ++i) {
        entries = readLog(i == 0 ? rotated : rotated + "." + QString::number(i));
        if (entries.size() != 1 || entries.first()["session_id"] != ids[i])
            qFatal("Rotation lost or reordered recent events");
    }
    if (QFile::exists(rotated + ".4"))
        qFatal("Rotation retained too many files");

    DiagnosticLog blocked(dir.path(), Level::Info);
    bool failed = false;
    QObject::connect(&blocked, &DiagnosticLog::writeFailed, [&] { failed = true; });
    blocked.record(Event::Started);
    if (!failed)
        qFatal("Write failure was silent");
}
