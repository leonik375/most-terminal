#include "MainWindow.h"
#ifdef Q_OS_LINUX
#include "mcp/DesktopBridge.h"
#endif
#include "ConnectionTree.h"
#include "TabManager.h"
#include <QTabBar>
#include "dialogs/ConnectionEditDialog.h"
#include "dialogs/PreferencesDialog.h"
#include "dialogs/ImportDialog.h"
#include "sync/ProfileSyncPlugin.h"
#include "sync/ProfileSyncPlugins.h"
#include "core/ConnectionManager.h"
#include "core/ClusterManager.h"
#include "core/SessionManager.h"
#include "core/Session.h"
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QLabel>
#include <QVBoxLayout>
#include "core/LibsshSession.h"
#include "core/SessionKeyAgent.h"
#include "credentials/CredentialProvider.h"
#include "credentials/CredentialProviders.h"
#include "db/Database.h"

#include <QApplication>
#include <QInputDialog>
#include <QSplitter>
#include <QMenuBar>
#include <QToolBar>
#include <QStatusBar>
#include <QSettings>
#include <QFileInfo>
#include <QDir>
#include <QMessageBox>
#include <QCloseEvent>
#include <QFutureWatcher>

#include <algorithm>

static QString defaultDbPath()
{
    return QFileInfo(QSettings().fileName()).absoluteDir().filePath("most.db");
}

MainWindow::MainWindow(QWidget *parent, const QString &logPath)
    : QMainWindow(parent), m_log(logPath, DiagnosticLog::configuredLevel())
{
    setWindowTitle("MOST Terminal");
    setMinimumSize(900, 600);

    connect(&m_log, &DiagnosticLog::writeFailed, this, [this] {
        statusBar()->showMessage(tr("Could not write the diagnostic log."), 10000);
    });
    m_log.record(DiagnosticLog::Event::Started);
    // Database
    m_db = new Database(this);
    QSettings settings;
    const QString dbPath = [&] {
        const QString s = settings.value("database/path").toString();
        return s.isEmpty() ? defaultDbPath() : s;
    }();
    if (!m_db->open(dbPath)) {
        m_log.record(DiagnosticLog::Event::DatabaseOpenFailed);
        QMessageBox::critical(this, "Database Error",
            "Could not open database:\n" + m_db->lastError());
    }

    m_manager = new ConnectionManager(m_db, this);
    m_sessions = new SessionManager(this, &m_log, m_manager);
    connect(m_sessions, &SessionManager::approvalRequested, this, &MainWindow::reviewRequest);
    m_cluster = new ClusterManager(this);

    // Panels
    m_tree = new ConnectionTree(m_manager, this);
    m_tabs = new TabManager(m_sessions, this);
    connect(m_tabs, &TabManager::retryRequested, this, &MainWindow::startConnection);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(m_tree);
    splitter->addWidget(m_tabs);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({240, 760});
    setCentralWidget(splitter);

#ifdef Q_OS_LINUX
    m_bridge = new DesktopBridge(m_manager, m_sessions, this);
    auto *sharing = new QPushButton(tr("MCP sharing active"));
    statusBar()->addPermanentWidget(sharing);
    sharing->hide();
    connect(sharing, &QPushButton::clicked, this, [this] { showPreferences(true); });
    connect(m_bridge, &DesktopBridge::sharingChanged, sharing, [this, sharing] {
        sharing->setVisible(!m_bridge->shared().isEmpty());
    });
#endif
    setupMenuBar();
    setupToolBar();
    setupStatusBar();
    restoreWindowState();
#ifdef Q_OS_LINUX
    if (m_db->isOpen() && !m_bridge->restore(dbPath))
        statusBar()->showMessage(tr("Could not restore MCP access. Check Preferences → MCP."));
#endif

    connect(m_tree, &ConnectionTree::editRequested, this, &MainWindow::editConnection);
    connect(m_tree, &ConnectionTree::connectionActivated,
            this,   &MainWindow::openConnection);
    connect(m_manager, &ConnectionManager::connectionAdded,
            m_tree,    &ConnectionTree::reload);
    connect(m_manager, &ConnectionManager::connectionUpdated,
            m_tree,    &ConnectionTree::reload);
    connect(m_manager, &ConnectionManager::connectionDeleted,
            m_tree,    &ConnectionTree::reload);
    connect(m_manager, &ConnectionManager::groupAdded,
            m_tree,    &ConnectionTree::reload);
    connect(m_manager, &ConnectionManager::groupUpdated,
            m_tree,    &ConnectionTree::reload);
    connect(m_manager, &ConnectionManager::groupDeleted,
            m_tree,    &ConnectionTree::reload);
    connect(m_manager, &ConnectionManager::batchImportDone,
            m_tree,    &ConnectionTree::reload);
}

MainWindow::~MainWindow()
{
#ifdef Q_OS_LINUX
    delete m_bridge;
#endif
    m_log.record(DiagnosticLog::Event::Stopped);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveWindowState();
    event->accept();
}

// ---------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------

namespace {
template<class Result, class Callback>
void watchCredential(QWidget *parent, DiagnosticLog *log, const QFuture<Result> &future, Callback callback)
{
    auto *watcher = new QFutureWatcher<Result>(parent);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, parent, [parent, log, watcher, callback] {
        watcher->deleteLater();
        if (watcher->isCanceled())
            return;
        if (watcher->future().resultCount() != 1) {
            log->record(DiagnosticLog::Event::CredentialUnavailable);
            QMessageBox::warning(parent, "Credentials unavailable", "The provider returned no credential.");
            return;
        }

        const auto result = watcher->result();
        if (!result.error.isEmpty()) {
            log->record(DiagnosticLog::Event::CredentialUnavailable);
            QMessageBox::warning(parent, "Credentials unavailable", result.error);
            return;
        }
        callback(result);
    });
    watcher->setFuture(future);
}
}

void MainWindow::openConnection(const QString &uuid)
{
    startConnection(uuid, {});
}

void MainWindow::startConnection(const QString &uuid, const QUuid &retryId)
{
    const Connection conn = m_manager->connectionByUuid(uuid);
    if (conn.uuid.isEmpty()) {
        if (!retryId.isNull())
            QMessageBox::warning(this, tr("Retry"), tr("This connection profile no longer exists."));
        return;
    }
    // A provider can finish after the old tab was moved, closed or retried.
    const auto launch = [this, retryId](const Connection &profile, SessionKeyAgent *agent = nullptr,
                                         const QByteArray &key = {}) {
        if (!retryId.isNull() && !m_sessions->sessionById(retryId)) {
            if (agent) agent->deleteLater();
            return;
        }
        const auto id = m_sessions->openSession(profile, agent, key);
        if (retryId.isNull()) return;
        auto *old = m_sessions->sessionById(retryId);
        auto *fresh = m_sessions->sessionById(id);
        if (!old || !fresh) return;
        m_tabs->tabBar()->moveTab(m_tabs->indexOf(fresh->terminalWidget()),
                                  m_tabs->indexOf(old->terminalWidget()));
        m_sessions->closeById(retryId);
    };
    if (conn.method == "sftp" && !LibsshSession::supports(conn)) {
        QMessageBox::warning(this, tr("SFTP"), tr("This profile uses unsupported SFTP routing or SSH options."));
        return;
    }
    if (conn.credentialProviderId.isEmpty()) {
        launch(conn);
        return;
    }

    if ((conn.authType != "password" && conn.authType != "key")
        || (conn.method != "ssh" && conn.method != "sftp") || conn.credentialReference.isEmpty()) {
        m_log.record(DiagnosticLog::Event::CredentialUnavailable);
        QMessageBox::warning(this, "Credentials unavailable",
            "Vault-backed credentials need a secret reference and an SSH or SFTP connection.");
        return;
    }

    auto *provider = credentialProvider(conn.credentialProviderId);
    if (!provider) {
        m_log.record(DiagnosticLog::Event::CredentialUnavailable);
        QMessageBox::warning(this, "Credentials unavailable",
            "The credential provider for this connection is unavailable.");
        return;
    }

    // A profile may be edited or deleted while the provider or ssh-add is running.
    const auto currentConnection = [this, conn]() -> Connection {
        Connection current = m_manager->connectionByUuid(conn.uuid);
        if (current.credentialProviderId != conn.credentialProviderId
            || current.credentialReference != conn.credentialReference
            || current.authType != conn.authType || current.method != conn.method
            || current.host != conn.host || current.port != conn.port || current.username != conn.username
            || current.extraSshOptions != conn.extraSshOptions || current.jumpHost != conn.jumpHost
            || current.jumpKeyPath != conn.jumpKeyPath || current.useAgent != conn.useAgent
            || current.proxyType != conn.proxyType || current.proxyHost != conn.proxyHost
            || current.proxyPort != conn.proxyPort || current.proxyUser != conn.proxyUser
            || current.proxyPassword != conn.proxyPassword)
            return {};
        return current;
    };

    if (conn.authType == "key") {
        auto *keys = privateKeyProvider(provider);
        if (!keys) {
            m_log.record(DiagnosticLog::Event::CredentialUnavailable);
            QMessageBox::warning(this, "Credentials unavailable", "The provider does not support private keys.");
            return;
        }
        watchCredential(this, &m_log, keys->readPrivateKey(conn.credentialReference, this),
                        [this, currentConnection, launch](const PrivateKeyResult &result) {
            const Connection current = currentConnection();
            if (current.uuid.isEmpty())
                return;
            if (LibsshSession::supports(current)) {
                if (!SessionKeyAgent::isPrivateKey(result.privateKey)) {
                    m_log.record(DiagnosticLog::Event::CredentialUnavailable);
                    QMessageBox::warning(this, "Credentials unavailable",
                                         "The secret does not contain a supported SSH private key.");
                    return;
                }
                launch(current, nullptr, result.privateKey);
                return;
            }
            auto *agent = new SessionKeyAgent(this);
            connect(agent, &SessionKeyAgent::failed, this, [this, agent](const QString &message) {
                agent->deleteLater();
                m_log.record(DiagnosticLog::Event::CredentialUnavailable);
                QMessageBox::warning(this, "Credentials unavailable", message);
            });
            connect(agent, &SessionKeyAgent::ready, this, [this, agent, currentConnection, launch] {
                const Connection current = currentConnection();
                if (current.uuid.isEmpty()) {
                    agent->deleteLater();
                    return;
                }
                launch(current, agent);
            });
            agent->load(result.privateKey);
        });
        return;
    }

    watchCredential(this, &m_log, provider->readPassword(conn.credentialReference, this),
                    [this, currentConnection, launch](const CredentialResult &result) {
        const bool validPassword = !result.password.isEmpty()
            && std::none_of(result.password.cbegin(), result.password.cend(), [](QChar ch) {
                return ch.category() == QChar::Other_Control
                    || ch.category() == QChar::Separator_Line || ch.category() == QChar::Separator_Paragraph;
            });
        if (!validPassword) {
            m_log.record(DiagnosticLog::Event::CredentialUnavailable);
            QMessageBox::warning(this, "Credentials unavailable",
                "The credential provider returned an empty password or a password containing control characters.");
            return;
        }
        Connection current = currentConnection();
        if (current.uuid.isEmpty())
            return;
        current.password = result.password;
        launch(current);
    });
}

void MainWindow::onNewConnection()
{
    editConnection({});
}

void MainWindow::editConnection(const QString &uuid)
{
    Connection conn = uuid.isEmpty() ? Connection::makeNew() : m_manager->connectionByUuid(uuid);
    if (conn.uuid.isEmpty()) return;
    ConnectionEditDialog dlg(conn, m_manager, this);
#ifdef Q_OS_LINUX
    dlg.setupMcpAccess(m_bridge);
#endif
    if (dlg.exec() == QDialog::Accepted) {
        conn = dlg.connection();
        const bool saved = uuid.isEmpty() ? m_manager->addConnection(conn) : m_manager->updateConnection(conn);
        if (!saved)
            QMessageBox::warning(this, "Could not save connection", m_db->lastError());
        else
            dlg.saveMcpSettings();
    }
}

void MainWindow::onNewGroup()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, "New Group", "Group name:",
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) return;

    Group g;
    g.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    g.name = name.trimmed();
    m_manager->addGroup(g);
}

void MainWindow::onImportAsbru()
{
    ImportDialog dlg(m_manager, this);
    dlg.exec();
}

void MainWindow::onPreferences()
{
    showPreferences(false);
}

void MainWindow::showPreferences(bool openMcp)
{
    PreferencesDialog dlg(m_db, this);
#ifdef Q_OS_LINUX
    dlg.setupMcpAccess(m_manager, m_bridge, openMcp);
#else
    Q_UNUSED(openMcp);
#endif
    if (dlg.exec() == QDialog::Accepted)
        m_log.setLevel(DiagnosticLog::configuredLevel());
}

void MainWindow::onAbout()
{
    QMessageBox::about(this, "About MOST Terminal",
        QStringLiteral("<h2>MOST Terminal %1</h2>"
        "<p>A modern Qt6-based connection manager.</p>"
        "<p>Inspired by Ásbrú Connection Manager.</p>").arg(QCoreApplication::applicationVersion()));
}

// ---------------------------------------------------------------------------
// UI setup
// ---------------------------------------------------------------------------

void MainWindow::setupMenuBar()
{
    auto *fileMenu = menuBar()->addMenu("&File");
    fileMenu->addAction("New Connection", QKeySequence::New, this, &MainWindow::onNewConnection);
    fileMenu->addAction("New Group",      this, &MainWindow::onNewGroup);
    fileMenu->addSeparator();
    fileMenu->addAction("Import from Ásbrú…", this, &MainWindow::onImportAsbru);
    const auto &syncPlugins = profileSyncPlugins();
    if (!syncPlugins.isEmpty()) {
        auto *syncMenu = fileMenu->addMenu("Sync profiles");
        for (auto *plugin : syncPlugins) {
            syncMenu->addAction(plugin->displayName(), this, [this, plugin] {
                plugin->synchronize(*m_manager, this);
            });
        }
    }
    fileMenu->addSeparator();
    fileMenu->addAction("Preferences…",   this, &MainWindow::onPreferences);
    fileMenu->addSeparator();
    fileMenu->addAction("Quit", QKeySequence::Quit, qApp, &QApplication::quit);

    auto *helpMenu = menuBar()->addMenu("&Help");
    helpMenu->addAction("About MOST Terminal", this, &MainWindow::onAbout);
    helpMenu->addAction("About Qt", qApp, &QApplication::aboutQt);
}

void MainWindow::reviewRequest(const SessionApproval &request)
{
    const bool opening = request.sessionId.isNull();
    if (!opening) {
        if (auto *session = m_sessions->sessionById(request.sessionId))
            m_tabs->setCurrentWidget(session->terminalWidget());
    }
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(opening ? tr("Review SSH connection")
                           : request.attaching ? tr("Review access to an existing SSH tab")
                                               : tr("Review terminal input"));
    auto *layout = new QVBoxLayout(dialog);
    auto addText = [layout](const QString &text) {
        auto *label = new QLabel;
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setText(text);
        layout->addWidget(label);
    };
    addText(tr("Agent %1 requests access to %2.").arg(request.agent, request.target));
    if (opening || request.attaching) {
        if (request.attaching) {
            addText(tr("Share existing session %1? The agent can read new output and send input "
                       "to the current foreground program. Check the selected tab for unfinished "
                       "commands, sensitive output or elevated privileges before sharing.")
                    .arg(request.sessionId.toString(QUuid::WithoutBraces)));
        } else {
            addText(tr("Open a new SSH tab and share its live terminal output with this agent? "
                       "This connection ignores local SSH configuration."));
        }
        addText(request.automaticCommands
            ? tr("This agent can send commands without further approval.")
            : tr("Each input line needs separate approval."));
    } else {
        addText(tr("Send the following text followed by Enter to session %1?")
                .arg(request.sessionId.toString(QUuid::WithoutBraces)));
        auto *preview = new QPlainTextEdit;
        preview->setReadOnly(true);
        preview->setPlainText(request.line);
        layout->addWidget(preview);
    }
    addText(tr("This request expires after 60 seconds."));
    auto *buttons = new QDialogButtonBox;
    buttons->addButton(opening ? tr("Open and share") : request.attaching ? tr("Share this tab")
                                                                      : tr("Send once"),
                       QDialogButtonBox::AcceptRole);
    auto *deny = buttons->addButton(tr("Deny"), QDialogButtonBox::RejectRole);
    deny->setDefault(true);
    deny->setFocus();
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(dialog, &QDialog::finished, m_sessions, [manager = m_sessions, key = request.requestId](int result) {
        manager->decide(key, result == QDialog::Accepted);
    });
    connect(m_sessions, &SessionManager::approvalEnded, dialog, [dialog, key = request.requestId](QUuid id) {
        if (id == key && dialog->isVisible()) dialog->reject();
    });
    dialog->resize(520, dialog->sizeHint().height());
    dialog->show();
}

void MainWindow::setupToolBar()
{
    auto *tb = addToolBar("Main");
    tb->setMovable(false);
    tb->addAction("New Connection", this, &MainWindow::onNewConnection);
    tb->addAction("New Group",      this, &MainWindow::onNewGroup);
    tb->addSeparator();
    auto *controls = addToolBar(tr("Agent control"));
    controls->setObjectName("agentControl");
    auto *interrupt = controls->addAction(tr("Interrupt"), this, [this] {
        if (auto *session = m_tabs->currentSession())
            m_sessions->interrupt(session->id());
    });
    interrupt->setToolTip(tr("Send Ctrl+C and deny pending agent input"));
    auto *takeOver = controls->addAction(tr("Take over"), this, [this] {
        if (auto *session = m_tabs->currentSession())
            m_sessions->takeOver(session->id());
    });
    takeOver->setToolTip(tr("End agent access and keep the tab open"));
    auto *revoke = controls->addAction(tr("Revoke and close"), m_tabs, &TabManager::closeCurrentTab);
    const auto updateControls = [this, interrupt, takeOver, revoke] {
        auto *session = m_tabs->currentSession();
        const bool shared = session && m_sessions->isAgentControlled(session->id());
        interrupt->setEnabled(shared && session->state() == Session::State::Connected);
        takeOver->setEnabled(shared);
        revoke->setEnabled(shared);
    };
    // Removing terminal widgets can change the active tab during manager teardown.
    connect(m_tabs, &QTabWidget::currentChanged, m_sessions, updateControls);
    connect(m_sessions, &SessionManager::sessionStateChanged, this, updateControls);
    connect(m_sessions, &SessionManager::controlChanged, this, updateControls);
    updateControls();
}

void MainWindow::setupStatusBar()
{
    if (statusBar()->currentMessage().isEmpty())
        statusBar()->showMessage("Ready");
}

void MainWindow::restoreWindowState()
{
    QSettings s;
    restoreGeometry(s.value("window/geometry").toByteArray());
    restoreState(s.value("window/state").toByteArray());
}

void MainWindow::saveWindowState()
{
    QSettings s;
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state",    saveState());
}
