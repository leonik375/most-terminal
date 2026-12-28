#include "core/LibsshSession.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <libssh/server.h>
#include <thread>
#ifdef MOST_TEST_DESKTOP
#include "core/Session.h"
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#endif

#ifndef _WIN32
#include <netinet/in.h>
#endif

namespace {
class Buffer final : public SessionOutput
{
public:
    qsizetype writeSome(QByteArrayView bytes) override
    {
        data.append(bytes.data(), bytes.size());
        return bytes.size();
    }
    QByteArray data;
};

void check(bool ok, const char *step)
{
    if (!ok)
        qFatal("Loopback SSH failed at %s", step);
}

// Only acknowledge the requests the client needs. Never run a shell or commands.
enum class Login { None, Saved, Automatic, Retry, Untrusted };
const QString fixturePassword = QStringLiteral("  test-å-密 %$  ");

void serve(ssh_bind listener, Login login)
{
    std::unique_ptr<ssh_session_struct, decltype(&ssh_free)> server(ssh_new(), ssh_free);
    check(server && ssh_bind_accept(listener, server.get()) == SSH_OK, "accept");
    check(ssh_handle_key_exchange(server.get()) == SSH_OK, "key exchange");
    std::unique_ptr<ssh_channel_struct, decltype(&ssh_channel_free)> channel(nullptr, ssh_channel_free);
    bool authenticated = false;
    bool pty = false;
    int attempts = 0;
    for (;;) {
        std::unique_ptr<ssh_message_struct, decltype(&ssh_message_free)> msg(
            ssh_message_get(server.get()), ssh_message_free);
        if (login == Login::Untrusted) {
            check(!msg, "untrusted host received a request");
            return;
        }
        check(bool(msg), "server message");
        const int type = ssh_message_type(msg.get());
        const int subtype = ssh_message_subtype(msg.get());
        if (type == SSH_REQUEST_SERVICE) {
            check(ssh_message_service_reply_success(msg.get()) == SSH_OK, "service");
        } else if (type == SSH_REQUEST_AUTH) {
            check(QByteArray(ssh_message_auth_user(msg.get())) == "fixture", "fixture username");
            if (login == Login::None) {
                check(subtype == SSH_AUTH_METHOD_NONE, "none auth");
            } else {
                if (subtype == SSH_AUTH_METHOD_PASSWORD) {
                    const QByteArray value(ssh_message_auth_password(msg.get()));
                    const bool retry = login == Login::Retry && attempts++ == 0;
                    check(value == (retry ? QByteArray("outdated") : fixturePassword.toUtf8()),
                          "password bytes");
                    if (!retry) {
                        check(ssh_message_auth_reply_success(msg.get(), 0) == SSH_OK, "password login");
                        authenticated = true;
                        continue;
                    }
                }
                ssh_message_auth_set_methods(msg.get(), SSH_AUTH_METHOD_PASSWORD);
                ssh_message_reply_default(msg.get());
                continue;
            }
            check(ssh_message_auth_reply_success(msg.get(), 0) == SSH_OK, "fixture login");
            authenticated = true;
        } else if (authenticated && type == SSH_REQUEST_CHANNEL_OPEN && subtype == SSH_CHANNEL_SESSION) {
            channel.reset(ssh_message_channel_request_open_reply_accept(msg.get()));
            check(bool(channel), "session channel");
        } else if (channel && type == SSH_REQUEST_CHANNEL && subtype == SSH_CHANNEL_REQUEST_PTY) {
            check(ssh_message_channel_request_reply_success(msg.get()) == SSH_OK, "remote PTY");
            pty = true;
        } else if (pty && type == SSH_REQUEST_CHANNEL && subtype == SSH_CHANNEL_REQUEST_SHELL) {
            check(ssh_message_channel_request_reply_success(msg.get()) == SSH_OK, "shell request");
            break;
        } else {
            ssh_message_reply_default(msg.get());
        }
    }

    char bytes[4];
    int offset = 0;
    while (offset < 4) {
        const int count = ssh_channel_read_timeout(channel.get(), bytes + offset, 4 - offset, 0, 5000);
        check(count > 0, "client data");
        offset += count;
    }
    check(QByteArray(bytes, 4) == "ping", "client payload");
    check(ssh_channel_write(channel.get(), "pong", 4) == 4, "server data");
    check(ssh_channel_send_eof(channel.get()) == SSH_OK, "EOF");
    ssh_channel_read_timeout(channel.get(), bytes, sizeof(bytes), 0, 3000);
    channel.reset();
    ssh_disconnect(server.get());
}
}

int main(int argc, char **argv)
{
#ifdef MOST_TEST_DESKTOP
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
#else
    QCoreApplication app(argc, argv);
#endif
    QTemporaryDir directory;
    const auto previous = QDir::currentPath();
    check(directory.isValid() && QDir::setCurrent(directory.path()), "temporary directory");

    std::unique_ptr<ssh_bind_struct, decltype(&ssh_bind_free)> listener(ssh_bind_new(), ssh_bind_free);
    ssh_key key = nullptr;
#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 12, 0)
    check(listener && ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key) == SSH_OK, "temporary host key");
#else
    check(listener && ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key) == SSH_OK, "temporary host key");
#endif
    const int port = 0;
    const bool parseConfig = false;
    check(ssh_bind_options_set(listener.get(), SSH_BIND_OPTIONS_PROCESS_CONFIG, &parseConfig) == SSH_OK
          && ssh_bind_options_set(listener.get(), SSH_BIND_OPTIONS_BINDADDR, "127.0.0.1") == SSH_OK
          && ssh_bind_options_set(listener.get(), SSH_BIND_OPTIONS_BINDPORT, &port) == SSH_OK
          && ssh_bind_options_set(listener.get(), SSH_BIND_OPTIONS_IMPORT_KEY, key) == SSH_OK
          && ssh_bind_listen(listener.get()) == SSH_OK, "loopback listener");
    sockaddr_in local{};
#ifdef _WIN32
    int length = sizeof(local);
#else
    socklen_t length = sizeof(local);
#endif
    check(getsockname(ssh_bind_get_fd(listener.get()), reinterpret_cast<sockaddr *>(&local), &length) == 0,
          "assigned port");
    auto profile = Connection::makeNew();
    profile.host = "127.0.0.1";
    profile.port = ntohs(local.sin_port);
    profile.username = "fixture";
    profile.extraSshOptions = "-F none -o BatchMode=yes -o StrictHostKeyChecking=yes -o UserKnownHostsFile=known_hosts";
    char *encoded = nullptr;
    check(ssh_pki_export_pubkey_base64(key, &encoded) == SSH_OK, "public key export");
    QFile hosts("known_hosts");
    check(hosts.open(QIODevice::WriteOnly), "temporary known_hosts");
    const auto entry = "[127.0.0.1]:" + QByteArray::number(profile.port) + " ssh-ed25519 " + encoded + "\n";
    ssh_string_free_char(encoded);
    check(hosts.write(entry) == entry.size(), "host pin");
    hosts.close();

    for (auto login : {Login::None, Login::Saved, Login::Automatic}) {
        profile.authType = login == Login::Automatic ? "auto" : "password";
        profile.password = login == Login::None ? QString() : fixturePassword;
        auto sink = std::make_unique<Buffer>();
        auto *output = sink.get();
        LibsshSession client(profile, std::move(sink), {}, {}, {});
        bool ready = false;
        QObject::connect(&client, &LibsshSession::channelReady, &client, [&] {
            ready = true;
            client.writeInput("ping");
        }, Qt::DirectConnection);
        std::jthread server(serve, listener.get(), login);
        client.start();
        check(client.wait(12000), "client timeout");
        if (!ready || output->data != "pong")
            qFatal("Unexpected SSH response: %s", output->data.constData());
        server.join();
    }
#ifdef MOST_TEST_DESKTOP
    if (QApplication::platformName() == "offscreen") {
        auto retry = profile;
        retry.extraSshOptions.replace("BatchMode=yes", "BatchMode=no");
        retry.password = "outdated";
        Session session(retry);
        QEventLoop loop;
        bool answered = false;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            auto *dialog = session.terminalWidget()->findChild<QDialog *>();
            if (!dialog || !dialog->isVisible()) return;
            check(!answered, "unexpected second prompt");
            auto *field = dialog->findChild<QLineEdit *>();
            check(field && field->echoMode() == QLineEdit::Password, "initial mask");
            check(dialog->findChild<QLabel *>()->text().contains("fixture@127.0.0.1"), "retry account");
            QApplication::clipboard()->setText(fixturePassword + "\r\n");
            field->paste();
            check(field->text() == fixturePassword, "paste preserves spaces");
            for (auto *button : dialog->findChildren<QPushButton *>()) {
                if (button->text() != "Show password") continue;
                button->click();
                check(field->echoMode() == QLineEdit::Normal, "show");
                button->click();
                check(field->echoMode() == QLineEdit::Password, "hide");
                answered = true;
                break;
            }
            check(answered, "visibility control");
            dialog->accept();
        });
        QObject::connect(&session, &Session::stateChanged, &loop, [&](Session::State state) {
            if (state == Session::State::Connected)
                check(session.sendShellInput("ping"), "submit payload");
            if (state == Session::State::Disconnected || state == Session::State::Failed) loop.quit();
        });
        std::jthread peer(serve, listener.get(), Login::Retry);
        poll.start(10);
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        session.start();
        loop.exec();
        check(answered && session.state() == Session::State::Disconnected, "password retry");
    }
#endif
    // With no trusted entry the same client must stop before authentication.
    check(hosts.open(QIODevice::WriteOnly | QIODevice::Truncate), "empty known_hosts");
    hosts.close();
    LibsshSession untrusted(profile, std::make_unique<Buffer>(), {}, {}, {});
    SessionLifecycle::Error failure = SessionLifecycle::Error::None;
    QObject::connect(&untrusted, &LibsshSession::failed, &untrusted,
                     [&](SessionLifecycle::Error code, const QString &) { failure = code; },
                     Qt::DirectConnection);
    std::jthread rejected(serve, listener.get(), Login::Untrusted);
    untrusted.start();
    check(untrusted.wait(12000) && failure == SessionLifecycle::Error::Authentication,
          "unknown host rejection");
    rejected.join();
    check(QDir::setCurrent(previous), "restore working directory");
}
