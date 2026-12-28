#include "core/ConnectionManager.h"
#include "core/LibsshSession.h"
#include "db/Database.h"
#include "import/AsbruImporter.h"
#include "methods/SshMethod.h"
#include "methods/SshOptions.h"

#include "ui/dialogs/ConnectionEditDialog.h"
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QTabWidget>
#include <QApplication>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <memory>

namespace {
void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

void verifyArgv(const Connection &profile)
{
    SshMethod ssh;
    const auto args = ssh.buildArgv(profile);
    require(args.first() == "ssh", "Expected OpenSSH as the executable");
    require(args.last() == "alice@host.example", "Host/user did not round trip");
    require(args.at(args.size() - 2) == "--", "Target must follow the end-of-options marker");
    require(args.contains("-N") && !args.contains("-t"), "Tunnel-only connection allocated a TTY");
    require(args.contains("-6") && args.contains("-C") && args.contains("-X") && args.contains("-g"),
            "Missing SSH flags");
    require(args.contains("-A"), "Agent forwarding did not round trip");
    require(args.contains("[::1]:8080:[::1]:80") && args.contains("9022:127.0.0.1:22")
                && args.contains("127.0.0.1:1080"), "Missing forwarding rule");
    require(args.contains("ProxyCommand=nc jump.example 22"), "Quoted advanced option split across arguments");
    require(!args.contains(SshOptions::randomSocksFlag), "Internal flag reached OpenSSH");

    const auto executable = QStandardPaths::findExecutable("ssh");
    if (executable.isEmpty()) {
        qInfo("OpenSSH is unavailable; skipped validation of the emitted argv against ssh -G.");
        return;
    }
    QProcess validation;
    validation.start(executable, QStringList{"-G", "-F", "none"} + args.mid(1));
    if (!validation.waitForStarted(5000))
        qFatal("Cannot start %s: %s", qPrintable(executable), qPrintable(validation.errorString()));
    if (!validation.waitForFinished(5000) || validation.exitCode() != 0)
        qFatal("%s rejected the generated SSH options (%d): %s", qPrintable(executable),
               validation.exitCode(), validation.readAllStandardError().constData());
    const auto config = validation.readAllStandardOutput();
    require(config.contains("addressfamily inet6")
                && config.contains("forwardx11 yes") && config.contains("requesttty false"),
            "OpenSSH resolved an unexpected address family, X11, or TTY setting");
    require(config.contains("proxycommand nc jump.example 22"), "OpenSSH did not retain the quoted value");
}

void verifyImportedRoutes(const QString &path, ConnectionManager &manager, Database &database)
{
    QFile yaml(path);
    require(yaml.open(QIODevice::WriteOnly), "Could not create route fixture");
    yaml.write(R"yaml(defaults:
  proxy: Proxy
  proxy ip: gateway.example
  proxy port: 1081
  proxy user: proxy-user
  proxy pass: "proxy 'secret % 123"
environments:
  inherited:
    ip: private.example
    use proxy: 0
  direct:
    ip: direct.example
    use proxy: 2
    proxy ip: ignored.example
    proxy user: ignored-user
    proxy pass: ignored-secret
  override:
    ip: private.example
    use proxy: 1
    proxy ip: "[2001:db8::1]"
    proxy user: local-user
    proxy pass: local-secret
  jump:
    ip: private.example
    port: 2222
    use proxy: 3
    jump ip: 2001:db8::2
    jump port: 2255
    jump user: bastion
    jump key: "/local/bastion's key%file"
    jump pass: separate-password
  pseudo:
    ip: private.example
    use proxy: 3
    jump ip: jump.example
    pseudo jump: true
  invalid:
    ip: private.example
    use proxy: 1
    proxy port: 65536
)yaml");
    yaml.close();

    AsbruImporter importer;
    require(importer.importFile(path, &manager, false) == 6, "Could not import SSH route fixture");
    auto inherited = manager.connectionByUuid("inherited");
    require(inherited.proxyType == "socks5" && inherited.proxyHost == "gateway.example"
                && inherited.proxyPort == 1081 && inherited.proxyUser == "proxy-user"
                && inherited.proxyPassword.isEmpty(), "Inherited proxy or password opt-out was lost");
    require(LibsshSession::supports(inherited), "Imported SOCKS proxy requires the compatibility backend");
    const auto direct = manager.connectionByUuid("direct");
    require(direct.proxyType.isEmpty() && direct.proxyHost.isEmpty() && direct.proxyUser.isEmpty()
                && direct.proxyPassword.isEmpty(), "Direct profile inherited a proxy");
    const auto jump = manager.connectionByUuid("jump");
    require(jump.jumpHost == "bastion@[2001:db8::2]:2255"
                && jump.jumpKeyPath == "/local/bastion's key%file" && jump.password.isEmpty(),
            "Jump endpoint, key, or separate authentication was lost");
    require(LibsshSession::supports(jump), "Imported single jump host requires the compatibility backend");
    SshMethod ssh;
    const auto jumpArgs = ssh.buildArgv(jump);
    require(jumpArgs.filter("ProxyCommand=").size() == 1
                && jumpArgs.filter("ProxyCommand=").first().contains("'[private.example]:2222'")
                && jumpArgs.filter("ProxyCommand=").first().contains("key%%%%file")
                && !jumpArgs.join(' ').contains("separate-password"), "Jump arguments were incorrect");
    require(manager.connectionByUuid("pseudo").proxyType == "asbru-pseudo-jump"
                && manager.connectionByUuid("invalid").proxyType == "asbru-invalid-route"
                && ssh.buildArgv(manager.connectionByUuid("pseudo")).isEmpty(),
            "Unsupported or invalid routes must be surfaced");
    require(!database.exportConnectionProfiles().contains("jump_key_path"),
            "Local jump key path appeared in the sync archive");

    require(importer.importFile(path, &manager, true) == 6, "Could not reimport SSH proxy passwords");
    inherited = manager.connectionByUuid("inherited");
    const auto overrideProxy = manager.connectionByUuid("override");
    require(inherited.proxyPassword == "proxy 'secret % 123" && inherited.password.isEmpty(),
            "Inherited proxy password imported into the wrong field");
    require(overrideProxy.proxyHost == "2001:db8::1" && overrideProxy.proxyPort == 8080
                && overrideProxy.proxyUser == "local-user" && overrideProxy.proxyPassword == "local-secret",
            "Connection-level SOCKS settings did not override the defaults");
    require(importer.importFile(path, &manager, false) == 6, "Could not reimport SSH routes without passwords");
    require(manager.connectionByUuid("inherited").proxyPassword == inherited.proxyPassword,
            "Reimport with password opt-out erased the existing password");

    const std::unique_ptr<QWidget> editor(ssh.optionsWidget());
    ssh.writeToWidget(inherited, editor.get());
    auto edited = inherited;
    ssh.readFromWidget(editor.get(), edited);
    require(edited.proxyType == inherited.proxyType && edited.proxyHost == inherited.proxyHost
                && edited.proxyPort == inherited.proxyPort && edited.proxyUser == inherited.proxyUser
                && edited.proxyPassword == inherited.proxyPassword, "Proxy settings changed after editing");

    require(yaml.open(QIODevice::WriteOnly), "Could not create inherited jump fixture");
    yaml.write(R"yaml(defaults:
  proxy: Jump
  jump ip: bastion.example
  jump port: 0
  jump user: ops
environments:
  inherited-jump:
    ip: internal.example
)yaml");
    yaml.close();
    require(importer.importFile(path, &manager, true) == 1, "Could not import inherited jump fixture");
    const auto inheritedJump = manager.connectionByUuid("inherited-jump");
    const auto inheritedArgs = ssh.buildArgv(inheritedJump);
    const qsizetype jumpIndex = inheritedArgs.indexOf("-J");
    require(jumpIndex >= 0 && inheritedArgs.value(jumpIndex + 1) == "ops@bastion.example",
            "Inherited jump did not generate a regular ProxyJump argument");
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir fixtures;
    require(fixtures.isValid(), "Could not create fixture directory");
    const auto path = fixtures.filePath("asbru.yml");
    QFile yaml(path);
    require(yaml.open(QIODevice::WriteOnly), "Could not create Ásbrú fixture");
    yaml.write(R"yaml(environments:
  ssh-test:
    name: SSH parity
    method: SSH
    ip: host.example
    port: 2222
    auth type: publickey
    passphrase user: alice
    public key: /local/key file
    options: '-6 -X -C -g -N -A -L [::1]:8080:[::1]:80 -R 9022:127.0.0.1:22 -D 127.0.0.1:1080 -o "ProxyCommand=nc jump.example 22"'
    ssh options:
      randomSocksTunnel: 1
)yaml");
    yaml.close();

    Database database;
    require(database.open(":memory:"), "Could not open SQLite");
    ConnectionManager manager(&database);
    AsbruImporter importer;
    require(importer.importFile(path, &manager, false) == 1, "Could not import Ásbrú SSH fixture");
    const auto imported = manager.connectionByUuid("ssh-test");
    require(imported.port == 2222, "Custom port did not import");
    require(imported.privateKeyPath == "/local/key file", "Key path did not import");
    require(SshOptions::parse(imported.extraSshOptions).randomSocks, "Random SOCKS configuration was lost");
    verifyArgv(imported);
    require(!LibsshSession::supports(imported), "OpenSSH-only flags lost their compatibility path");
    auto native = imported;
    auto nativeOptions = SshOptions::parse(native.extraSshOptions);
    nativeOptions.advanced.clear();
    native.extraSshOptions = nativeOptions.serialize();
    native.jumpHost = "first.example,ops@second.example";
#if !BIFROST_LIBSSH_SERVER_CALLBACKS
    // The client-only library needs separate remote and agent forwarding profiles.
    native.useAgent = false;
#endif
    require(LibsshSession::supports(native), "Structured forwarding options or jump chain left the native backend");

    SshMethod ssh;
    const std::unique_ptr<QWidget> editor(ssh.optionsWidget());
    ssh.writeToWidget(imported, editor.get());
    auto edited = imported;
    ssh.readFromWidget(editor.get(), edited);
    require(SshOptions::parse(edited.extraSshOptions).randomSocks, "Random SOCKS did not survive editing");
    require(ssh.buildArgv(edited) == ssh.buildArgv(imported), "Editing changed the imported SSH argv");
    require(manager.updateConnection(edited), "Could not save edited SSH profile");
    verifyArgv(manager.connectionByUuid("ssh-test"));

    auto interactive = Connection::makeNew();
    interactive.host = "host.example";
    require(ssh.buildArgv(interactive).contains("-t"), "Default SSH session lost its terminal");
    interactive.authType = "agent";
    require(LibsshSession::supports(interactive), "Agent authentication requires the compatibility backend");
    require(!ssh.buildArgv(interactive).contains("IdentitiesOnly=yes"),
            "SSH agent authentication suppressed agent identities");
    verifyImportedRoutes(path, manager, database);

    require(yaml.open(QIODevice::WriteOnly | QIODevice::Truncate), "Open fallback fixture");
    yaml.write("environments:\n  auto-login:\n    auth type: userpass\n    auth fallback: 1\n"
               "  password-only:\n    auth type: userpass\n    auth fallback: 0\n");
    yaml.close();
    require(importer.importFile(path, &manager, false) == 2, "Import fallback settings");
    auto saved = manager.connectionByUuid("auto-login");
    require(saved.authType == "auto" && manager.connectionByUuid("password-only").authType == "password",
            "Imported authentication fallback mismatch");
    saved.name = "Password test";
    saved.host = "host.invalid";
    saved.password = "  fixture-%  ";
    ConnectionEditDialog edit(saved, &manager);
    edit.show();
    auto *tabs = edit.findChild<QTabWidget *>();
    auto *general = tabs->widget(0);
    require(general->findChild<QCheckBox *>("tryDefaultKeys")->isChecked(), "Missing fallback choice");
    QLineEdit *password = nullptr;
    for (auto *field : general->findChildren<QLineEdit *>())
        if (field->echoMode() == QLineEdit::Password) password = field;
    require(password && password->text() == saved.password, "Saved password must start masked");
    auto *toggle = password->parentWidget()->findChild<QPushButton *>();
    require(toggle != nullptr, "No password toggle");
    toggle->click();
    require(password->echoMode() == QLineEdit::Normal, "Show password");
    tabs->setCurrentIndex(1);
    require(password->echoMode() == QLineEdit::Password, "Leaving the page must hide the password");
    require(QMetaObject::invokeMethod(&edit, "onAccepted") && edit.result() == QDialog::Accepted
            && edit.connection().authType == "auto" && edit.connection().password == saved.password, "Showing a password changed the saved text");
}
