#pragma once
#include "core/Connection.h"
#include "platform/Socket.h"
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <pwd.h>
#include <unistd.h>

static QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

static bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// Disposable loopback listener. The only server programs are internal-sftp
// and an echo fixture. No input from the client is interpreted as a command.
static int startFixture(QTemporaryDir &dir, QProcess &server, Connection &profile, bool files)
{
    const auto sshd = QStandardPaths::findExecutable("sshd");
    const auto keygen = QStandardPaths::findExecutable("ssh-keygen");
    if (sshd.isEmpty() || keygen.isEmpty() || geteuid() == 0) return 77;
    if (!dir.isValid()) return 1;
    const auto path = dir.path();
    auto socket = Platform::Socket::reserveLoopback();
    const auto port = socket.localPort();
    if (!port) return 1;
    for (const auto &name : {"host", "client"}) {
        if (QProcess::execute(keygen, {"-q", "-t", "ed25519", "-N", "", "-f", dir.filePath(name)}))
            return 1;
    }
    const auto remote = dir.filePath("remote");
    if (!QDir().mkdir(remote)
        || !writeFile(dir.filePath("known_hosts"), "[127.0.0.1]:" + QByteArray::number(port)
                      + " " + readFile(dir.filePath("host.pub")))) return 1;
    const auto config = QStringLiteral(
        "ListenAddress 127.0.0.1\nPort %1\nHostKey %2/host\nPidFile %2/pid\n"
        "AuthorizedKeysFile %2/client.pub\nAuthenticationMethods publickey\n"
        "PasswordAuthentication no\nKbdInteractiveAuthentication no\nDisableForwarding yes\n"
        "Subsystem sftp internal-sftp\nForceCommand %3\n").arg(port).arg(path)
        .arg(files ? "internal-sftp -d " + remote : QStringLiteral("/bin/cat"));
    if (!writeFile(dir.filePath("config"), config.toUtf8())) return 1;
    socket = {};
    server.setProcessChannelMode(QProcess::MergedChannels);
    server.start(sshd, {"-D", "-e", "-f", dir.filePath("config")});
    if (!server.waitForReadyRead(5000) || !server.readAll().contains("Server listening")) {
        qWarning("Temporary sshd failed to start");
        return 1;
    }
    profile = Connection::makeNew();
    profile.method = files ? "sftp" : "ssh";
    profile.host = "127.0.0.1";
    profile.port = port;
    profile.username = QString::fromLocal8Bit(getpwuid(geteuid())->pw_name);
    profile.authType = "key";
    profile.privateKeyPath = dir.filePath("client");
    profile.extraSshOptions = "-o BatchMode=yes -o StrictHostKeyChecking=yes -o UserKnownHostsFile="
                              + dir.filePath("known_hosts");
    if (files) profile.extraSshOptions.prepend("-F none ");
    return 0;
}
