#include "ui/PasswordField.h"
#include "SshMethod.h"
#include "SshOptions.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QScrollArea>
#include <QSpinBox>
#include <QUrl>

namespace {
class SshOptionsWidget final : public QWidget
{
public:
    explicit SshOptionsWidget(QWidget *parent)
        : QWidget(parent)
    {
        auto *form = new QFormLayout(this);
        addressFamily->addItem("Default", QString());
        addressFamily->addItem("IPv4", "-4");
        addressFamily->addItem("IPv6", "-6");
        x11->addItem("Default", QString());
        x11->addItem("Enabled", "-X");
        x11->addItem("Trusted", "-Y");
        x11->addItem("Disabled", "-x");
        jumpHost->setPlaceholderText("user@jump.example.com");
        jumpKey->setPlaceholderText("Local private key path");
        route->addItem("OpenSSH defaults", QString());
        route->addItem("Jump host", "jump");
        route->addItem("SOCKS5 proxy", "socks5");
        route->addItem("HTTP proxy", "http");
        route->addItem("Ásbrú pseudo-jump (unsupported)", "asbru-pseudo-jump");
        route->addItem("Invalid imported route", "asbru-invalid-route");
        proxyPort->setRange(1, 65535);
        extras->setPlaceholderText("-o ServerAliveInterval=30");
        form->addRow("Address family", addressFamily);
        form->addRow("Route", route);
        form->addRow("Jump host", jumpHost);
        form->addRow("Jump host key", jumpKey);
        form->addRow("Proxy host", proxyHost);
        form->addRow("Proxy port", proxyPort);
        form->addRow("Proxy username", proxyUser);
        form->addRow("Proxy password", proxyPassword);
        connect(route, &QComboBox::currentIndexChanged, this, [this, form] {
            const auto type = route->currentData().toString();
            const bool jump = type == "jump" || type == "asbru-pseudo-jump";
            const bool proxy = type == "socks5" || type == "http";
            form->setRowVisible(jumpHost, jump);
            form->setRowVisible(jumpKey, jump);
            form->setRowVisible(proxyHost, proxy);
            form->setRowVisible(proxyPort, proxy);
            form->setRowVisible(proxyUser, proxy);
            form->setRowVisible(proxyPassword, proxy);
        });
        route->setCurrentIndex(-1);
        route->setCurrentIndex(0);
        form->addRow("X11 forwarding", x11);
        form->addRow(compression);
        form->addRow(agent);
        form->addRow(tunnelOnly);
        form->addRow(allowRemoteClients);
        form->addRow(randomSocks);
        addRules(form, "Local forwards", local, "127.0.0.1:8080:internal.example:80");
        addRules(form, "Remote forwards", remote, "8080:127.0.0.1:80");
        addRules(form, "SOCKS forwards", socks, "127.0.0.1:1080");
        form->addRow("Advanced arguments", extras);
    }

    QComboBox *addressFamily = new QComboBox;
    QComboBox *x11 = new QComboBox;
    QComboBox *route = new QComboBox;
    QLineEdit *jumpHost = new QLineEdit;
    QLineEdit *jumpKey = new QLineEdit;
    QLineEdit *proxyHost = new QLineEdit;
    QSpinBox *proxyPort = new QSpinBox;
    QLineEdit *proxyUser = new QLineEdit;
    PasswordField *proxyPassword = new PasswordField;
    QLineEdit *extras = new QLineEdit;
    QCheckBox *compression = new QCheckBox("Enable compression");
    QCheckBox *agent = new QCheckBox("Forward SSH agent");
    QCheckBox *tunnelOnly = new QCheckBox("Open tunnels without a remote shell");
    QCheckBox *allowRemoteClients = new QCheckBox("Allow other hosts to use local forwards");
    QCheckBox *randomSocks = new QCheckBox("Open a SOCKS proxy on an available port");
    QPlainTextEdit *local = new QPlainTextEdit;
    QPlainTextEdit *remote = new QPlainTextEdit;
    QPlainTextEdit *socks = new QPlainTextEdit;

private:
    static void addRules(QFormLayout *form, const QString &label, QPlainTextEdit *edit,
                         const QString &example)
    {
        edit->setPlaceholderText(example);
        edit->setToolTip("Enter one OpenSSH forwarding rule per line.");
        edit->setMaximumHeight(edit->fontMetrics().lineSpacing() * 3 + 12);
        form->addRow(label, edit);
    }
};

QStringList forwardingRules(const QPlainTextEdit *editor)
{
    QStringList rules;
    for (const auto &line : editor->toPlainText().split('\n')) {
        const QString rule = line.trimmed();
        if (!rule.isEmpty())
            rules.append(rule);
    }
    return rules;
}
}

QStringList SshMethod::buildArgv(const Connection &conn) const
{
    return buildArgv(conn, {});
}

QString SshMethod::proxyCommand(const QStringList &arguments)
{
    QStringList quoted;
    for (QString argument : arguments) {
        argument.replace('%', "%%");
        argument.replace('\'', "'\"'\"'");
        quoted << '\'' + argument + '\'';
    }
    return "ProxyCommand=" + quoted.join(' ');
}

QStringList SshMethod::buildArgv(const Connection &conn, const QString &proxyCommandOption) const
{
    if (conn.proxyType.startsWith("asbru-"))
        return {};
    const auto options = SshOptions::parse(conn.extraSshOptions);
    QStringList args{"ssh", "-p", QString::number(conn.port)};
    if (!options.tunnelOnly)
        args << "-t";

    if (!conn.privateKeyPath.isEmpty())
        args << "-i" << conn.privateKeyPath;
    if (!conn.privateKeyPath.isEmpty() || (!conn.useAgent && conn.authType != "agent" && conn.authType != "auto"))
        args << "-o" << "IdentitiesOnly=yes";
    if (conn.useAgent || conn.authType == "agent")
        args << "-A";

    if (!proxyCommandOption.isEmpty()) {
        args << "-o" << proxyCommandOption;
    } else if (!conn.jumpHost.isEmpty()) {
        if (conn.jumpKeyPath.isEmpty()) {
            args << "-J" << conn.jumpHost;
        } else {
            const QUrl jump("ssh://" + conn.jumpHost, QUrl::StrictMode);
            if (!jump.isValid() || jump.host().isEmpty() || !jump.path().isEmpty()
                || !jump.password().isEmpty() || jump.hasFragment() || jump.hasQuery())
                return {};
            QString host = conn.host;
            if (host.startsWith('[') && host.endsWith(']'))
                host = host.mid(1, host.size() - 2);
            const QString destination = QString("[%1]:%2").arg(host).arg(conn.port);
            // IdentityFile allows escaped tokens without the pre-expansion stat done by -i.
            QString keyPath = conn.jumpKeyPath;
            keyPath.replace('%', "%%");
            keyPath.replace('\\', "\\\\");
            keyPath.replace('"', "\\\"");
            const QString identity = "IdentityFile=\"" + keyPath + '"';
            QStringList proxyArgs{"ssh", "-o", identity, "-o", "IdentitiesOnly=yes",
                                  "-o", "StrictHostKeyChecking=ask", "-W", destination};
            if (jump.port() != -1)
                proxyArgs << "-p" << QString::number(jump.port());
            if (!jump.userName().isEmpty())
                proxyArgs << "-l" << jump.userName();
            proxyArgs << "--" << jump.host();
            args << "-o" << proxyCommand(proxyArgs);
        }
    } else if (conn.proxyType == "socks5" || conn.proxyType == "http") {
        return {};
    }

    args << options.arguments();
    // OpenSSH uses the first value for this setting. An explicit advanced
    // option takes precedence over the Bifrost default.
    args << "-o" << "StrictHostKeyChecking=ask" << "--";
    args << (conn.username.isEmpty() ? conn.host : conn.username + '@' + conn.host);
    return args;
}

QWidget *SshMethod::optionsWidget(QWidget *parent) const
{
    auto *scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(new SshOptionsWidget(scroll));
    return scroll;
}

void SshMethod::writeToWidget(const Connection &conn, QWidget *widget) const
{
    auto *form = static_cast<SshOptionsWidget *>(static_cast<QScrollArea *>(widget)->widget());
    auto options = SshOptions::parse(conn.extraSshOptions);
    form->addressFamily->setCurrentIndex(form->addressFamily->findData(options.addressFamily));
    form->x11->setCurrentIndex(form->x11->findData(options.x11));
    form->jumpHost->setText(conn.jumpHost);
    form->jumpKey->setText(conn.jumpKeyPath);
    const QString route = !conn.jumpHost.isEmpty() && !conn.proxyType.startsWith("asbru-")
        ? QStringLiteral("jump") : conn.proxyType;
    form->route->setCurrentIndex(qMax(0, form->route->findData(route)));
    form->proxyHost->setText(conn.proxyHost);
    form->proxyPort->setValue(conn.proxyPort > 0 ? conn.proxyPort : 8080);
    form->proxyUser->setText(conn.proxyUser);
    form->proxyPassword->setText(conn.proxyPassword);
    form->compression->setChecked(options.compression);
    form->agent->setChecked(conn.useAgent);
    form->tunnelOnly->setChecked(options.tunnelOnly);
    form->allowRemoteClients->setChecked(options.allowRemoteForwardClients);
    form->randomSocks->setChecked(options.randomSocks);
    form->local->setPlainText(options.localForwards.join('\n'));
    form->remote->setPlainText(options.remoteForwards.join('\n'));
    form->socks->setPlainText(options.socksForwards.join('\n'));
    SshOptions advanced;
    advanced.advanced = options.advanced;
    form->extras->setText(advanced.serialize());
}

void SshMethod::readFromWidget(QWidget *widget, Connection &conn) const
{
    const auto *form = static_cast<SshOptionsWidget *>(static_cast<QScrollArea *>(widget)->widget());
    SshOptions options;
    options.addressFamily = form->addressFamily->currentData().toString();
    options.x11 = form->x11->currentData().toString();
    options.compression = form->compression->isChecked();
    options.tunnelOnly = form->tunnelOnly->isChecked();
    options.allowRemoteForwardClients = form->allowRemoteClients->isChecked();
    options.randomSocks = form->randomSocks->isChecked();
    options.localForwards = forwardingRules(form->local);
    options.remoteForwards = forwardingRules(form->remote);
    options.socksForwards = forwardingRules(form->socks);
    options.advanced = QProcess::splitCommand(form->extras->text());
    const QString route = form->route->currentData().toString();
    const bool jump = route == "jump" || route == "asbru-pseudo-jump";
    const bool proxy = route == "socks5" || route == "http";
    conn.jumpHost = jump ? form->jumpHost->text().trimmed() : QString();
    conn.jumpKeyPath = jump ? form->jumpKey->text() : QString();
    conn.proxyType = route == "jump"
        ? (conn.jumpHost.isEmpty() ? QStringLiteral("asbru-invalid-route") : QString()) : route;
    conn.proxyHost = proxy ? form->proxyHost->text().trimmed() : QString();
    conn.proxyPort = proxy ? form->proxyPort->value() : 0;
    conn.proxyUser = proxy ? form->proxyUser->text() : QString();
    conn.proxyPassword = proxy ? form->proxyPassword->text() : QString();
    conn.useAgent = form->agent->isChecked();
    conn.extraSshOptions = options.serialize();
}
