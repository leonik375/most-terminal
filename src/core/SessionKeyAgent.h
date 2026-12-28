#pragma once

#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

class SessionKeyAgent : public QObject
{
    Q_OBJECT
public:
    explicit SessionKeyAgent(QObject *parent = nullptr);
    ~SessionKeyAgent() override;

    static constexpr qsizetype maxKeyBytes = 256 * 1024;
    static bool isPrivateKey(const QByteArray &key);
    void load(QByteArray key);
    QString socketPath() const;
    QString publicKeyPath() const;

signals:
    void ready();
    void failed(const QString &message);

private:
    void loadIdentity();
    void identityCommandFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void fail(const QString &message);

    enum class Stage { Starting, AddingKey, ReadingPublicKey, Ready, Failed };
    Stage m_stage = Stage::Starting;
    QTemporaryDir m_directory;
    QProcess m_agent;
    QProcess m_command;
    QTimer m_probe;
    QTimer m_startDeadline;
    QByteArray m_key;
};
