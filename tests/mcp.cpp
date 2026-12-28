#include "core/ConnectionManager.h"
#include "core/SessionManager.h"
#include "core/Session.h"
#include "mcp/DesktopBridge.h"
#include "mcp/Approvals.h"
#include "ui/dialogs/ConnectionEditDialog.h"
#include "ui/dialogs/PreferencesDialog.h"
#include <QComboBox>
#include <QCheckBox>
#include <QLineEdit>
#include <QTabWidget>
#include "ui/MainWindow.h"
#include "ssh-fixture.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTableWidget>
#include <QPushButton>
#include "db/Database.h"
#include <QSettings>
#include <QThread>
#include <QTimer>

using Object = QJsonObject;

static void check(bool valid, const char *step)
{
    if (!valid) qFatal("MCP integration failed at %s", step);
}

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

struct Client {
    QProcess process;
    int serial = 0;
    explicit Client(const QString &path)
    {
        process.start(path, QStringList{});
        check(process.waitForStarted(), "launch");
    }

    ~Client()
    {
        process.closeWriteChannel();
        process.waitForFinished(2000);
    }

    void send(const QString &method, Object params, bool notification = false)
    {
        Object request{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
        if (!notification) request.insert("id", ++serial);
        process.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    }

    Object receive()
    {
        check(waitUntil([&] { return process.canReadLine(); }), "response timeout");
        const auto reply = QJsonDocument::fromJson(process.readLine()).object();
        check(reply.value("id").toInt() == serial && reply.value("jsonrpc") == "2.0", "envelope");
        return reply;
    }

    void initialize()
    {
        send("initialize", {{"protocolVersion", "2025-11-25"}, {"capabilities", Object{}},
                            {"clientInfo", Object{{"name", "fixture"}, {"version", "1"}}}});
        check(receive()["result"].toObject()["protocolVersion"] == "2025-11-25", "initialize");
        send("notifications/initialized", {}, true);
    }

    void tool(const QString &name, const Object &args = {})
    {
        send("tools/call", {{"name", name}, {"arguments", args}});
    }

    Object result(bool error = false)
    {
        const auto reply = receive()["result"].toObject();
        check(reply["isError"] == error, "tool result");
        const auto text = reply["content"].toArray().first().toObject()["text"].toString();
        const auto data = QJsonDocument::fromJson(text.toUtf8()).object();
        check(!data.isEmpty(), "tool data");
        return data;
    }
};

static void chooseApprovals(QDialog &dialog, McpApprovals settings, bool save)
{
    auto *tabs = dialog.findChild<QTabWidget *>();
    auto *open = dialog.findChild<QComboBox *>("mcpConnection");
    auto *command = dialog.findChild<QComboBox *>("mcpCommand");
    check(tabs && open && command, "MCP tab settings");
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->tabText(i) == "MCP") tabs->setCurrentIndex(i);
    check(tabs->currentWidget()->isAncestorOf(open) && tabs->currentWidget()->isAncestorOf(command),
          "MCP tab enabled");
    open->setCurrentIndex(open->findData(int(settings.connection)));
    command->setCurrentIndex(command->findData(int(settings.command)));
    if (save) check(QMetaObject::invokeMethod(&dialog, "onAccepted") && dialog.result() == QDialog::Accepted,
                    "save approval settings");
    else dialog.reject();
}

static void editAccess(MainWindow &window, const QSet<QString> &temporary,
                       const QSet<QString> &permanent, bool save, bool indicator = false)
{
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<PreferencesDialog *>(QApplication::activeModalWidget());
        check(dialog != nullptr, "MCP preferences");
        auto *list = dialog->findChild<QTableWidget *>("mcpAccess");
        auto *tabs = dialog->findChild<QTabWidget *>();
        check(list && tabs && list->rowCount() == 2, "eligible profiles");
        if (indicator) check(tabs->currentWidget()->isAncestorOf(list), "indicator opens MCP tab");
        for (int i = 0; i < tabs->count(); ++i)
            if (tabs->tabText(i) == "MCP") tabs->setCurrentIndex(i);
        for (int row = 0; row < list->rowCount(); ++row) {
            const auto id = list->item(row, 2)->data(Qt::UserRole).toString();
            list->item(row, 0)->setCheckState(temporary.contains(id) ? Qt::Checked : Qt::Unchecked);
            list->item(row, 1)->setCheckState(permanent.contains(id) ? Qt::Checked : Qt::Unchecked);
            check((list->item(row, 0)->checkState() == Qt::Checked)
                  == (temporary.contains(id) || permanent.contains(id)), "permanent implies shared");
        }
        if (save) QMetaObject::invokeMethod(dialog, "onAccepted");
        else dialog->reject();
    });
    if (indicator) {
        for (auto *button : window.findChildren<QPushButton *>())
            if (button->text() == "MCP sharing active") return button->click();
        qFatal("Missing MCP status button");
    }
    for (auto *action : window.findChildren<QAction *>())
        check(action->text() != "MCP access…", "obsolete menu entry");
    check(QMetaObject::invokeMethod(&window, "onPreferences"), "open preferences");
}

static void testAccess(const QTemporaryDir &home)
{
    const auto path = home.filePath("access.db");
    const auto log = home.filePath("access.jsonl");
    QSettings().setValue("database/path", path);
    Connection profile = Connection::makeNew();
    profile.name = "Permanent";
    profile.username = "test";
    profile.host = "first.invalid";
    auto other = profile;
    other.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    other.name = "Temporary";
    {
        MainWindow window(nullptr, log);
        auto *profiles = window.findChild<ConnectionManager *>();
        auto *bridge = window.findChild<DesktopBridge *>();
        check(profiles->addConnection(profile) && profiles->addConnection(other), "test profiles");
        editAccess(window, {other.uuid}, {profile.uuid}, false);
        check(bridge->shared().isEmpty(), "cancel sharing");
        editAccess(window, {other.uuid}, {}, true);
        auto setProfile = [&](bool enabled, bool save) {
            ConnectionEditDialog edit(profile, profiles);
            edit.setupMcpAccess(bridge);
            auto *share = edit.findChild<QCheckBox *>("mcpShare");
            auto *permanent = edit.findChild<QCheckBox *>("mcpPermanent");
            check(share && permanent && share->isEnabled()
                  && share->isChecked() == bridge->shared().contains(profile.uuid)
                  && permanent->isChecked() == bridge->permanent().contains(profile.uuid), "profile controls");
            if (enabled) permanent->setChecked(true);
            else share->setChecked(false);
            check(share->isChecked() == enabled && permanent->isChecked() == enabled, "linked checkboxes");
            chooseApprovals(edit, McpApprovals{}, save);
            if (save) {
                profile = edit.connection();
                check(profiles->updateConnection(profile), "profile sharing save");
            }
            edit.saveMcpSettings();
            check(bridge->shared().contains(other.uuid), "unrelated profile unchanged");
        };
        setProfile(true, false);
        check(!bridge->shared().contains(profile.uuid), "cancel profile sharing");
        setProfile(true, true);
        check(bridge->permanent().contains(profile.uuid), "permanent from editor");
        setProfile(false, true);
        check(!bridge->shared().contains(profile.uuid), "disable from editor");
        setProfile(true, true);
        check(bridge->shared().size() == 2 && bridge->permanent() == QSet<QString>{profile.uuid},
              "temporary and permanent");
    }
    {
        MainWindow window(nullptr, log);
        auto *bridge = window.findChild<DesktopBridge *>();
        check(bridge->shared() == QSet<QString>{profile.uuid}, "restore permanent only");
        auto *profiles = window.findChild<ConnectionManager *>();
        ConnectionEditDialog edited(profile, profiles);
        edited.setupMcpAccess(bridge);
        for (auto *field : edited.findChildren<QLineEdit *>())
            if (field->text() == profile.host) field->setText("different.invalid");
        chooseApprovals(edited, McpApprovals{}, true);
        check(!edited.findChild<QCheckBox *>("mcpShare")->isChecked(), "new host resets sharing");
        auto blocked = profile;
        blocked.jumpHost = "jump.invalid";
        ConnectionEditDialog indirect(blocked, profiles);
        indirect.setupMcpAccess(bridge);
        check(!indirect.findChild<QCheckBox *>("mcpShare")->isEnabled(), "ineligible sharing disabled");
        editAccess(window, {profile.uuid}, {}, true, true);
        check(bridge->permanent().isEmpty() && bridge->shared().size() == 1, "downgrade");
    }
    {
        MainWindow window(nullptr, log);
        check(window.findChild<DesktopBridge *>()->shared().isEmpty(), "temporary expired");
        editAccess(window, {}, {profile.uuid}, true);
    }
    {
        Database db;
        profile.host = "changed.invalid";
        check(db.open(path) && db.saveConnection(profile), "offline profile change");
    }
    {
        MainWindow window(nullptr, log);
        check(window.findChild<DesktopBridge *>()->shared().isEmpty(), "changed host not restored");
        editAccess(window, {}, {profile.uuid}, true);
        editAccess(window, {}, {}, true);
    }
    MainWindow window(nullptr, log);
    check(window.findChild<DesktopBridge *>()->shared().isEmpty(), "revocation persisted");
}

int main(int argc, char **argv)
{
    QTemporaryDir home;
    check(home.isValid(), "runtime directory");
    for (const auto key : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR"})
        qputenv(key, home.path().toUtf8());
    QApplication app(argc, argv);
    app.setOrganizationName("most-test");
    app.setApplicationName("mcp");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    if (!app.arguments().contains("--loopback")) testAccess(home);
    QSettings().setValue("database/path", home.filePath("test.db"));
    MainWindow window(nullptr, home.filePath("test.jsonl"));
    auto *profiles = window.findChild<ConnectionManager *>();
    auto *manager = window.findChild<SessionManager *>();
    auto *bridge = window.findChild<DesktopBridge *>();
    const auto path = app.arguments().at(1);
    Client client(path);
    const auto meta = Object{{"io.modelcontextprotocol/protocolVersion", "2026-07-28"},
        {"io.modelcontextprotocol/clientInfo", Object{{"name", "fixture"}, {"version", "1"}}},
        {"io.modelcontextprotocol/clientCapabilities", Object{}}};
    client.send("server/discover", {{"_meta", meta}});
    const auto discover = client.receive()["result"].toObject();
    check(discover["supportedVersions"].toArray().contains("2026-07-28")
          && discover["resultType"] == "complete", "discover");
    client.send("tools/list", {{"_meta", meta}});
    check(client.receive()["result"].toObject()["tools"].toArray().size() == 8, "modern list");
    client.send("tools/call", {{"_meta", meta}, {"name", "list_connections"}, {"arguments", Object{}}});
    const auto disabled = client.receive()["result"].toObject();
    check(disabled["resultType"] == "complete" && disabled["isError"].toBool(), "modern tool");
    client.initialize();
    client.tool("list_connections");
    client.result(true);
    client.tool("send_input", {{"line", "missing session"}});
    check(client.receive()["error"].toObject()["code"] == -32602, "invalid arguments");

    auto profile = Connection::makeNew();
    profile.host = "host.invalid";
    profile.username = "private-user";
    QTemporaryDir dir(QDir::home().filePath(".most-mcp-XXXXXX"));
    QProcess server;
    const bool live = app.arguments().contains("--loopback");
    if (live) {
        if (int result = startFixture(dir, server, profile, false)) return result;
    }
    profile.name = "Shared";
    auto hidden = profile;
    hidden.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    hidden.name = "Private";
    check(profiles->addConnection(profile) && profiles->addConnection(hidden), "save profiles");
    using Mode = McpApprovals;
    auto defaults = [&](Mode policy, bool save = true) {
        PreferencesDialog prefs(nullptr);
        chooseApprovals(prefs, policy, save);
    };
    auto overrideProfile = [&](Mode policy, bool save = true) {
        ConnectionEditDialog edit(profile, profiles);
        chooseApprovals(edit, policy, save);
        if (save) {
            profile = edit.connection();
            check(profiles->updateConnection(profile), "profile update");
            edit.saveMcpSettings();
        }
    };
    defaults({Mode::Automatic, Mode::Automatic}, false);
    overrideProfile({Mode::Automatic, Mode::Automatic}, false);
    check(Mode::effective(profile.uuid).connection == Mode::Ask
        && Mode::effective(profile.uuid).command == Mode::Ask, "defaults and cancel");
    defaults({Mode::Automatic, Mode::Ask});
    overrideProfile({Mode::Ask, Mode::Automatic});
    check(Mode::effective(profile.uuid).connection == Mode::Ask
        && Mode::effective(profile.uuid).command == Mode::Automatic
        && Mode::effective(hidden.uuid).connection == Mode::Automatic
        && Mode::effective(hidden.uuid).command == Mode::Ask, "independent profile overrides");
    overrideProfile({Mode::Inherit, Mode::Inherit});
    defaults({Mode::Ask, Mode::Ask});
    editAccess(window, {profile.uuid}, {}, true);
    check(bridge && bridge->shared() == QSet<QString>{profile.uuid}, "sharing");
    client.tool("list_connections");
    const auto entries = client.result()["connections"].toArray();
    check(entries.size() == 1 && entries.first().toObject() == Object{
          {"name", profile.name}, {"connection_id", profile.uuid}}, "profile filtering");
    auto listSessions = [](Client &caller) {
        caller.tool("list_sessions");
        const auto result = caller.result();
        check(result["sessions"].isArray(), "sessions array");
        return result["sessions"].toArray();
    };
    check(listSessions(client).isEmpty(), "no running sessions");
    client.tool("request_session", {{"connection_id", hidden.uuid}});
    client.result(true);
    auto review = [&]() -> QDialog * {
        for (auto *dialog : window.findChildren<QDialog *>())
            if (dialog->isVisible() && dialog->windowTitle().startsWith("Review")) return dialog;
        return nullptr;
    };
    const Object open{{"connection_id", profile.uuid}};
    client.tool("request_session", open);
    check(waitUntil(review), "connection approval");
    review()->reject();
    client.result(true);
    client.tool("request_session", open);
    check(waitUntil(review), "cancellation prompt");
    client.send("notifications/cancelled", {{"requestId", client.serial}}, true);
    check(waitUntil([&] { return !review(); }) && manager->inspect().isEmpty(), "cancelled");
    if (!live) {
        client.tool("request_session", open);
        check(waitUntil(review), "disconnect prompt");
        client.process.closeWriteChannel();
        check(waitUntil([&] { return !review(); }), "EOF cancels approval");
        check(profiles->updateConnection(profile) && bridge->shared().isEmpty(), "edit invalidation");
        return 0;
    }

    hidden.extraSshOptions.prepend("-F none ");
    const auto privateId = manager->openSession(hidden);
    check(waitUntil([&] {
        for (const auto &info : manager->inspect())
            if (info.id == privateId && info.state == SessionLifecycle::State::Connected) return true;
        return false;
    }), "private tab connected");
    check(listSessions(client).isEmpty(), "unshared running tab hidden");

    client.tool("attach_session", {{"session_id", privateId.toString(QUuid::WithoutBraces)}});
    client.result(true);
    check(!review(), "unshared attach denied");

    Client other(path);
    other.initialize();
    for (int round = 0; round < 4; ++round) {
        if (round == 1) defaults({Mode::Automatic, Mode::Ask});
        if (round == 2) {
            defaults({Mode::Automatic, Mode::Automatic});
            overrideProfile({Mode::Ask, Mode::Inherit});
            check(bridge->configure({profile.uuid}), "share after override");
        }
        if (round == 3) {
            defaults({Mode::Ask, Mode::Ask});
            overrideProfile({Mode::Automatic, Mode::Automatic});
            check(bridge->configure({profile.uuid}), "share automatic profile");
        }
        client.tool("request_session", open);
        if (round == 0 || round == 2) {
            check(waitUntil(review), "open prompt");
            review()->accept();
        }
        const auto id = client.result()["session_id"].toString();
        check(!id.isEmpty() && !review(), "assigned id and no stale dialog");
        const Object scope{{"session_id", id}};
        check(waitUntil([&] {
            client.tool("session_status", scope);
            return client.result()["state"] == "Connected";
        }), "connected");
        Object entry{{"session_id", id}, {"connection_id", profile.uuid}, {"name", profile.name},
                     {"state", "Connected"}, {"controlled_by_client", true}};
        check(listSessions(client) == QJsonArray{entry}, "own session metadata");
        entry["controlled_by_client"] = false;
        check(listSessions(other) == QJsonArray{entry}, "another client sees metadata only");
        other.tool("attach_session", scope);
        other.result(true);
        check(!review(), "cannot steal a controlled tab");
        other.tool("read_output", scope);
        other.result(true);
        client.tool("send_input", {{"session_id", id}, {"line", "forbidden\nline"}});
        client.result(true);
        client.tool("send_input", {{"session_id", id}, {"line", "hello-mcp"}});
        if (round < 2) {
            check(waitUntil(review), "input prompt");
            review()->accept();
        }
        client.result();
        check(!review(), "no stale input dialog");
        QString text;
        check(waitUntil([&] {
            client.tool("read_output", scope);
            text += client.result()["text"].toString();
            return text.contains("hello-mcp");
        }), "echo output");
        if (round == 0) {
            client.tool("release_session", scope);
            check(client.result()["released"].toBool(), "release");
        } else if (round == 1) {
            check(manager->takeOver(QUuid(id)), "takeover");
        } else if (round == 2) {
            check(bridge->configure({}), "stop sharing");
        } else {
            client.process.closeWriteChannel();
            check(waitUntil([&] { return !manager->isAgentControlled(QUuid(id)); }), "live EOF");
        }
        if (round < 3) {
            client.tool("read_output", scope);
            client.result(true);
        }
        if (round == 2) check(bridge->configure({profile.uuid}), "resume sharing");
        check(listSessions(other) == QJsonArray{entry}, "released tab remains active");
        if (round == 0 || round == 3) {
            other.tool("attach_session", scope);
            check(waitUntil(review) && review()->windowTitle().contains("existing"), "explicit attach review");
            review()->reject();
            other.result(true);
            other.tool("attach_session", scope);
            check(waitUntil(review), "reattach prompt");
            review()->accept();
            check(other.result() == Object{{"session_id", id}, {"state", "Connected"}}
                  && manager->inspect().size() == 2, "same tab, same session");
            other.tool("read_output", scope);
            check(!other.result()["text"].toString().contains("hello-mcp"), "no replay");
            other.tool("send_input", {{"session_id", id}, {"line", "attached-echo"}});
            if (round == 0) {
                check(waitUntil(review), "attached command review");
                review()->accept();
            }
            other.result();
            QString output;
            check(waitUntil([&] {
                other.tool("read_output", scope);
                output += other.result()["text"].toString();
                return output.contains("attached-echo");
            }), "attached output");
            check(manager->takeOver(QUuid(id)), "take over attached tab");
            other.tool("read_output", scope);
            other.result(true);
        }
        check(!manager->isAgentControlled(QUuid(id)) && manager->closeById(QUuid(id)), "local control");
        check(listSessions(other).isEmpty(), "closed tab disappears");
    }
    const auto human = manager->openSession(profiles->connectionByUuid(profile.uuid));
    check(waitUntil([&] { return manager->sessionById(human)->isActive(); }), "desktop tab connected");
    const Object humanScope{{"session_id", human.toString(QUuid::WithoutBraces)}};
    other.tool("attach_session", humanScope);
    check(waitUntil(review), "desktop tab prompt");
    manager->sessionById(human)->localInput();
    other.result(true);
    check(!review() && !manager->isAgentControlled(human), "typing cancels pending attachment");
    other.tool("attach_session", humanScope);
    check(waitUntil(review), "review desktop tab again");
    review()->accept();
    check(other.result()["state"] == "Connected" && manager->isAgentControlled(human),
          "attach to human tab");
    manager->sessionById(human)->localInput();
    check(!manager->isAgentControlled(human), "local input revokes attachment");
    other.tool("attach_session", humanScope);
    check(waitUntil(review) && manager->closeById(human), "close while reviewing");
    other.result(true);
    check(!review(), "close dismisses review");
    other.process.closeWriteChannel();
    check(waitUntil([&] { return other.process.state() == QProcess::NotRunning; })
          && other.process.exitStatus() == QProcess::NormalExit && other.process.exitCode() == 0
          && other.process.readAllStandardOutput().isEmpty(), "clean EOF without stray replies");
    check(manager->closeById(privateId), "close private tab");
    const auto records = readFile(home.filePath("test.jsonl"));
    check(records.contains("AttachApproved") && records.contains("OpenAutoApproved") && records.contains("InputAutoApproved")
          && records.contains("OpenApproved") && records.contains("InputApproved")
          && !records.contains("hello-mcp"), "redacted approval log");
    check(profiles->deleteConnection(profile.uuid)
          && Mode::load(profile.uuid).command == Mode::Inherit, "delete clears overrides");
    server.terminate();
    server.waitForFinished();
    return 0;
}
