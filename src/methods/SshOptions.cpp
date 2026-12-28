#include "SshOptions.h"

#include <QProcess>

namespace {
void appendForwarding(QStringList &args, const QString &flag, const QStringList &rules)
{
    for (const auto &rule : rules)
        args << flag << rule;
}
}

// Ásbrú writes these options as a series of OpenSSH arguments. The Qt
// tokenizer preserves quoted values while keeping operators as literal text.
SshOptions SshOptions::parse(const QString &text)
{
    SshOptions options;
    const auto args = QProcess::splitCommand(text);
    for (qsizetype i = 0; i < args.size(); ++i) {
        const auto &arg = args.at(i);
        if (arg == "-4" || arg == "-6") {
            options.addressFamily = arg;
        } else if (arg == "-X" || arg == "-x" || arg == "-Y") {
            options.x11 = arg;
        } else if (arg == "-N") {
            options.tunnelOnly = true;
        } else if (arg == "-C") {
            options.compression = true;
        } else if (arg == "-g") {
            options.allowRemoteForwardClients = true;
        } else if (arg == randomSocksFlag) {
            options.randomSocks = true;
        } else if ((arg == "-L" || arg == "-R" || arg == "-D") && i + 1 < args.size()
                   && !args.at(i + 1).startsWith('-')) {
            auto &rules = arg == "-L" ? options.localForwards
                : arg == "-R" ? options.remoteForwards : options.socksForwards;
            rules.append(args.at(++i));
        } else {
            // Options that take a value can legitimately contain a flag as
            // that value. Keep those pairs opaque when loading the editor.
            options.advanced.append(arg);
            if (arg.size() == 2 && arg.startsWith('-')
                && QStringLiteral("BbcDEeFIiJLlmOoPpQRSWw").contains(arg.at(1))
                && i + 1 < args.size()) {
                options.advanced.append(args.at(++i));
            }
        }
    }
    return options;
}

QStringList SshOptions::arguments() const
{
    QStringList args;
    if (!addressFamily.isEmpty()) args << addressFamily;
    if (!x11.isEmpty()) args << x11;
    if (tunnelOnly) args << "-N";
    if (compression) args << "-C";
    if (allowRemoteForwardClients) args << "-g";
    appendForwarding(args, "-L", localForwards);
    appendForwarding(args, "-R", remoteForwards);
    appendForwarding(args, "-D", socksForwards);
    return args + advanced;
}

QString SshOptions::serialize() const
{
    auto args = arguments();
    if (randomSocks)
        args << randomSocksFlag;
    for (auto &arg : args) {
        if (arg.contains('"') || arg.contains(' ') || arg.contains('\t') || arg.isEmpty())
            arg = '"' + arg.replace("\"", "\"\"\"") + '"';
    }
    return args.join(' ');
}
