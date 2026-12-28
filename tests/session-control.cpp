#include "core/ConnectionManager.h"
#include "core/Session.h"
#include "core/SessionManager.h"
#include "ui/MainWindow.h"
#include "ui/TabManager.h"
#include "ui/TerminalWidget.h"
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QPlainTextEdit>
#include <QKeyEvent>
#include <QThread>
#include <QToolButton>
#include <QTabBar>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#ifdef Q_OS_LINUX
#include "ssh-fixture.h"
#endif

static bool waitUntil(auto predicate)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    return predicate();
}

static QDialog *review(MainWindow &window)
{
    for (auto *dialog : window.findChildren<QDialog *>())
        if (dialog->isVisible() && dialog->windowTitle().startsWith("Review")) return dialog;
    return nullptr;
}

int main(int argc, char **argv)
{
    QTemporaryDir home;
    if (!home.isValid()) return 1;
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    qputenv("XDG_DATA_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    app.setOrganizationName("most-test");
    app.setApplicationName("session-control");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QSettings().setValue("database/path", home.filePath("test.db"));
    const auto log = home.filePath("test.jsonl");
    MainWindow window(nullptr, log);
    for (auto *action : window.findChildren<QAction *>())
        if (action->text().remove('&').compare("Delete ALL", Qt::CaseInsensitive) == 0)
            qFatal("Bulk deletion action exposed");
    auto *manager = window.findChild<SessionManager *>();
    auto *profiles = window.findChild<ConnectionManager *>();
    auto *tabs = window.findChild<TabManager *>();
    auto profile = Connection::makeNew();
    profile.name = "fixture";
    profile.username = "test";
    profile.host = "host.invalid";
    auto client = manager->createAgent("private-label");
    if (!client || manager->createAgent("bad\nname") || !profiles->addConnection(profile))
        qFatal("Agent setup or validation failed");
    if (!client->requestLine("no access").isNull() || !client->requestOpen("missing").isNull())
        qFatal("Unscoped request accepted");
    auto key = client->requestOpen(profile.uuid);
    if (key.isNull() || !review(window) || tabs->count() || !client->requestOpen(profile.uuid).isNull())
        qFatal("Opening a session must wait for human approval");
    review(window)->reject();
    if (manager->decide(key, true) || tabs->count()) qFatal("Replayed approval");
    key = client->requestOpen(profile.uuid);
    profile.preCommands.append({"fixture", true});
    if (!profiles->updateConnection(profile) || review(window) || manager->decide(key, true)
        || !client->requestOpen(profile.uuid).isNull())
        qFatal("Changed profile or local hook allowed");
    profile.preCommands.clear();
    profile.extraSshOptions = "-D 12345";
    if (!profiles->updateConnection(profile) || !client->requestOpen(profile.uuid).isNull())
        qFatal("Forwarding allowed");
    profile.extraSshOptions.clear();
    if (!profiles->updateConnection(profile)) return 1;
    key = client->requestOpen(profile.uuid);
    client.reset();
    if (key.isNull() || manager->decide(key, true) || review(window))
        qFatal("Orphaned request stayed active");
#ifdef Q_OS_LINUX
    if (!app.arguments().contains("--loopback")) {
        // Leave an attached tab for MainWindow destruction. Removing the terminal
        // changes currentIndex after the session manager has started teardown.
        profile.extraSshOptions = "-D 12345";
        profile.method = "sftp";
        manager->openSession(profile);
        return tabs->count() == 1 && tabs->currentSession()->state() == Session::State::Failed ? 0 : 1;
    }
    QTemporaryDir dir(QDir::home().filePath(".most-control-XXXXXX"));
    QProcess server;
    if (int result = startFixture(dir, server, profile, false)) return result;
    Group group;
    group.name = "Test Group";
    if (!profiles->addGroup(group)) return 1;
    profile.parentGroupUuid = group.uuid;
    profile.name = "Echo";
    auto failed = profile;
    failed.port = 0;
    if (!profiles->addConnection(failed)) return 1;
    const auto failedId = manager->openSession(failed);
    if (tabs->tabText(0) != "Echo-Test Group"
        || !waitUntil([&] { return tabs->currentSession()->state() == Session::State::Failed; }))
        qFatal("Profile label missing before connection");
    auto sibling = failed;
    sibling.name = "Other";
    sibling.uuid = QUuid::createUuid().toString();
    const auto siblingId = manager->openSession(sibling);
    auto *siblingView = tabs->currentWidget();
    if (!profiles->updateConnection(profile)) return 1;
    for (auto *button : tabs->tabBar()->findChildren<QToolButton *>()) {
        if (button->text() == "Retry") {
            button->click();
            break;
        }
    }
    if (manager->sessionById(failedId) || tabs->count() != 2 || tabs->widget(1) != siblingView
        || tabs->currentIndex() != 0 || !waitUntil([&] { return tabs->currentSession()->isActive(); })
        || tabs->tabText(0) != "Echo-Test Group")
        qFatal("Retry did not reconnect the failed tab with the saved profile");
    manager->closeById(siblingId);
    tabs->closeCurrentTab();
    // A user/password profile may work through a default SSH identity.
    // Isolate identity discovery with a temporary config and a disposable key.
    auto automatic = profile;
    automatic.authType = "auto";
    automatic.password = "unused-fixture-password";
    automatic.privateKeyPath.clear();
    const auto config = dir.filePath("client_config");
    if (!writeFile(config, "Host *\n  IdentityFile " + profile.privateKeyPath.toUtf8()
                        + "\n  IdentitiesOnly yes\n  IdentityAgent none\n")) return 1;
    automatic.extraSshOptions.prepend("-F " + config + " ");
    const auto automaticId = manager->openSession(automatic);
    if (!waitUntil([&] { return manager->sessionById(automaticId)->isActive(); }))
        qFatal("Default identity skipped when a password was saved");
    manager->closeById(automaticId);
    client = manager->createAgent("private-label");
    auto other = manager->createAgent("private-label");
    QString received;
    QObject::connect(client.get(), &AgentSession::output, [&](const QString &text) { received += text; });
    key = client->requestOpen(profile.uuid);
    if (key.isNull() || !review(window)) return 1;
    review(window)->accept();
    const auto id = client->sessionId();
    if (id.isNull() || manager->decide(key, true)
        || !waitUntil([&] { return tabs->currentSession() && tabs->currentSession()->isActive(); })) {
        qWarning("Agent session did not start: %s", server.readAll().constData());
        return 1;
    }
    const auto snapshot = manager->inspect();
    if (snapshot.size() != 1 || snapshot.first().id != id || !snapshot.first().agentControlled
        || tabs->tabText(0) != "[Agent] Echo-Test Group" || !other->requestLine("wrong client").isNull()
        || !client->requestLine("bad\nline").isNull() || !client->requestLine("bad\033").isNull())
        return 1;
    const auto text = QStringLiteral("private-content");
    key = client->requestLine(text);
    auto *dialog = review(window);
    if (key.isNull() || !dialog || dialog->findChild<QPlainTextEdit *>()->toPlainText() != text)
        return 1;
    dialog->accept();
    if (manager->decide(key, true) || !waitUntil([&] { return received.contains(text); }))
        return 1;
    key = client->requestLine("must be revoked");
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Take over") action->trigger();
    if (key.isNull() || manager->isAgentControlled(id) || review(window) || manager->decide(key, true)
        || !client->requestLine("stale").isNull() || !client->requestOpen(profile.uuid).isNull()
        || !tabs->currentSession()->isActive() || tabs->tabText(0).startsWith("[Agent]"))
        return 1;
    auto *term = qobject_cast<TerminalWidget *>(tabs->currentWidget());
    term->receivedData("local-only");
    QPointer<Session> session = tabs->currentSession();
    if (received.contains("local-only") || !manager->interrupt(id) || !manager->closeById(id)
        || manager->closeById(id) || !waitUntil([&] { return !session; })) return 1;
    // A real terminal keystroke or closing the tab must invalidate an open review.
    for (bool typing : {true, false}) {
        auto next = manager->createAgent("fixture");
        if (next->requestOpen(profile.uuid).isNull() || !review(window)) return 1;
        review(window)->accept();
        QPointer<Session> active = tabs->currentSession();
        if (!active || !waitUntil([&] { return active && active->isActive(); })) return 1;
        const auto nextId = next->sessionId();
        key = next->requestLine("cancel me");
        if (key.isNull() || !review(window)) return 1;
        if (typing) {
            QKeyEvent keyPress(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a");
            auto *focus = active->terminalWidget();
            while (focus->focusProxy()) focus = focus->focusProxy();
            QApplication::sendEvent(focus, &keyPress);
            if (!waitUntil([&] { return !manager->isAgentControlled(nextId); })
                || !active || !active->isActive()) {
                qWarning("Typing in %s failed to end agent access", focus->metaObject()->className());
                return 1;
            }
            tabs->closeCurrentTab();
        } else {
            for (auto *action : window.findChildren<QAction *>())
                if (action->text() == "Revoke and close") action->trigger();
        }
        if (manager->decide(key, true) || review(window) || tabs->count() || !next->sessionId().isNull()
            || !waitUntil([&] { return !active; })) return 1;
    }
    server.terminate();
    server.waitForFinished();
    const auto events = readFile(log);
    if (events.contains("private-") || events.contains("127.0.0.1") || events.contains("must be revoked")
        || !events.contains("InputApproved") || !events.contains("Released")
        || !events.contains("Interrupted") || !events.contains("RequestDenied")) return 1;
#endif
    return 0;
}
