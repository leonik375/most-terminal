#pragma once

#include <QObject>
#include <QJsonObject>

class SessionLifecycle;

// Written on the session manager's thread. Only typed events cross this boundary.
class DiagnosticLog final : public QObject
{
    Q_OBJECT
public:
    enum class Level { Off, Error, Info, Debug };
    Q_ENUM(Level)
    enum class Event { Started, Stopped, DatabaseOpenFailed, CredentialUnavailable };
    Q_ENUM(Event)
    enum class Control { OpenApproved, AttachApproved, InputApproved, OpenAutoApproved, InputAutoApproved, RequestDenied, Released, Interrupted };
    Q_ENUM(Control)
    void record(Control event, const QUuid &sessionId);

    explicit DiagnosticLog(QString path, Level level, qint64 maxBytes = 1024 * 1024);
    static QString defaultPath();
    static Level configuredLevel();
    void setLevel(Level level) { m_level = level; }
    void record(Event event);
    void record(const SessionLifecycle &session);

signals:
    void writeFailed();

private:
    void write(Level severity, QJsonObject fields);
    bool append(const QByteArray &line) const;

    const QString m_path;
    Level m_level;
    const qint64 m_maxBytes;
};
