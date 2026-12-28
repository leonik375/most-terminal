#include "SessionKeyAgent.h"
#include "platform/Process.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSaveFile>

SessionKeyAgent::SessionKeyAgent(QObject *parent)
    : QObject(parent), m_directory(QDir::temp().filePath("bifrost-agent-XXXXXX"))
{
    m_agent.setStandardOutputFile(QProcess::nullDevice());
    m_agent.setStandardErrorFile(QProcess::nullDevice());
    m_command.setStandardErrorFile(QProcess::nullDevice());

    Platform::stopWithParent(m_agent);

    connect(&m_agent, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail("Could not start ssh-agent. Check that the OpenSSH client tools are installed.");
    });
    connect(&m_agent, &QProcess::finished, this, [this] {
        fail("The session SSH agent stopped.");
    });
    connect(&m_command, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail("Could not start ssh-add. Check that the OpenSSH client tools are installed.");
    });
    connect(&m_command, &QProcess::started, this, [this] {
        if (m_stage != Stage::AddingKey)
            return;
        const auto written = m_command.write(m_key);
        const auto size = m_key.size();
        m_key.fill('\0');
        m_key.clear();
        m_command.closeWriteChannel();
        if (written != size)
            fail("Could not pass the private key to ssh-add.");
    });
    connect(&m_command, &QProcess::finished, this, &SessionKeyAgent::identityCommandFinished);

    m_probe.setInterval(25);
    connect(&m_probe, &QTimer::timeout, this, [this] {
        if (QFile::exists(socketPath()))
            loadIdentity();
    });
    m_startDeadline.setSingleShot(true);
    connect(&m_startDeadline, &QTimer::timeout, this, [this] {
        fail("Timed out waiting for the session SSH agent.");
    });
}

SessionKeyAgent::~SessionKeyAgent()
{
    m_key.fill('\0');
    // Disconnect before stopping child processes, so teardown cannot emit failure.
    disconnect(&m_agent, nullptr, this, nullptr);
    disconnect(&m_command, nullptr, this, nullptr);
    for (auto *process : {&m_command, &m_agent}) {
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    }
}

bool SessionKeyAgent::isPrivateKey(const QByteArray &key)
{
    // OpenSSH and the PEM private-key formats accepted by ssh-add.
    if (key.size() > maxKeyBytes || key.contains('\0'))
        return false;
    const auto newline = key.indexOf('\n');
    const auto header = key.left(newline < 0 ? key.size() : newline).trimmed();
    return header.startsWith("-----BEGIN ") && header.endsWith("PRIVATE KEY-----");
}

void SessionKeyAgent::load(QByteArray key)
{
    if (!m_directory.isValid()) {
        fail("Could not create a private directory for the session SSH agent.");
        return;
    }
    if (!isPrivateKey(key)) {
        fail("The secret does not contain a supported SSH private key.");
        return;
    }
    key.replace("\r\n", "\n");
    if (!key.endsWith('\n'))
        key.append('\n');
    m_key = std::move(key);

    m_probe.start();
    m_startDeadline.start(5000);
    m_agent.start("ssh-agent", {"-D", "-a", socketPath()});
}

QString SessionKeyAgent::socketPath() const
{
    return m_directory.filePath("agent");
}

QString SessionKeyAgent::publicKeyPath() const
{
    return m_directory.filePath("identity.pub");
}

void SessionKeyAgent::loadIdentity()
{
    m_probe.stop();
    m_startDeadline.stop();
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("SSH_AUTH_SOCK", socketPath());
    environment.insert("SSH_ASKPASS", QCoreApplication::applicationFilePath());
    environment.insert("SSH_ASKPASS_REQUIRE", "force");
    environment.insert("BIFROST_KEY_ASKPASS", "1");
    m_command.setProcessEnvironment(environment);

    m_stage = Stage::AddingKey;
    m_command.start("ssh-add", {"-q", "-k", "-"});
}

void SessionKeyAgent::identityCommandFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    if (m_stage != Stage::AddingKey && m_stage != Stage::ReadingPublicKey)
        return;

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        fail("Could not load the SSH private key. Check its format and passphrase.");
        return;
    }
    if (m_stage == Stage::AddingKey) {
        m_command.readAllStandardOutput();
        m_stage = Stage::ReadingPublicKey;
        m_command.start("ssh-add", {"-L"});
        return;
    }

    const auto publicKey = m_command.readAllStandardOutput();
    QSaveFile file(publicKeyPath());
    if (publicKey.count('\n') != 1 || !file.open(QIODevice::WriteOnly)
        || file.write(publicKey) != publicKey.size() || !file.commit()) {
        fail("Could not prepare the public identity for this SSH session.");
        return;
    }
    m_stage = Stage::Ready;
    emit ready();
}

void SessionKeyAgent::fail(const QString &message)
{
    if (m_stage == Stage::Failed || m_stage == Stage::Ready)
        return;
    m_stage = Stage::Failed;
    m_probe.stop();
    m_startDeadline.stop();
    m_key.fill('\0');
    m_key.clear();
    emit failed(message);
}
