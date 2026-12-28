#include "ui/PasswordField.h"
#include "ConnectionEditDialog.h"
#include "McpApprovalTab.h"
#include "core/ConnectionManager.h"
#include "core/SessionKeyAgent.h"
#include "credentials/CredentialProvider.h"
#include "credentials/CredentialProviders.h"
#include "methods/BaseMethod.h"
#include "methods/SshMethod.h"
#include "methods/SftpMethod.h"
#include "methods/TelnetMethod.h"

#include "ui/TerminalWidget.h"

#include <QTabWidget>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QComboBox>
#include <QCheckBox>
#include <QTextEdit>
#include <QDialogButtonBox>
#include <QStackedWidget>
#include <QLabel>
#include <QPushButton>
#include <QFileDialog>
#include <QRadioButton>
#include <QButtonGroup>
#include <QGroupBox>
#include <QMessageBox>
#include <QFile>
#include <QFileInfo>
#include <QScopedValueRollback>
#include <QFutureWatcher>

// ---------------------------------------------------------------------------
// Method registry (mirrors Session.cpp — keep in sync or centralise later)
// ---------------------------------------------------------------------------
static const QList<BaseMethod*>& allMethods()
{
    static SshMethod    ssh;
    static SftpMethod   sftp;
    static TelnetMethod telnet;
    static QList<BaseMethod*> list{&ssh, &sftp, &telnet};
    return list;
}

// ---------------------------------------------------------------------------

ConnectionEditDialog::ConnectionEditDialog(const Connection &conn,
                                           ConnectionManager *manager,
                                           QWidget *parent)
    : QDialog(parent), m_conn(conn), m_manager(manager)
{
    setWindowTitle(conn.uuid.isEmpty() ? "New Connection" : "Edit Connection");
    setMinimumWidth(560);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(makeGeneralTab(),  "General");

    // Method options tab — stacked, one page per method
    m_methodStack = new QStackedWidget;
    for (auto *m : allMethods())
        m_methodStack->addWidget(m->optionsWidget());
    m_tabs->addTab(m_methodStack, "Method");
#ifdef Q_OS_LINUX
    if (m_conn.uuid.isEmpty()) m_conn.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_tabs->addTab(m_mcp = new McpApprovalTab(m_conn.uuid), tr("MCP"));
#endif

    // Expect, Pre/Post, Variables tabs — placeholder labels for now
    auto *expectPlaceholder = new QLabel("Expect rules editor — coming soon");
    expectPlaceholder->setAlignment(Qt::AlignCenter);
    m_tabs->addTab(expectPlaceholder, "Expect");

    auto *prepostPlaceholder = new QLabel("Pre/Post commands editor — coming soon");
    prepostPlaceholder->setAlignment(Qt::AlignCenter);
    m_tabs->addTab(prepostPlaceholder, "Pre/Post");

    auto *varsPlaceholder = new QLabel("Variables editor — coming soon");
    varsPlaceholder->setAlignment(Qt::AlignCenter);
    m_tabs->addTab(varsPlaceholder, "Variables");

    m_tabs->addTab(makeTerminalTab(), "Terminal");
    m_tabs->addTab(makeNotesTab(),    "Notes");

    m_buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs);
    layout->addWidget(m_buttons);

    connect(m_buttons, &QDialogButtonBox::accepted, this, &ConnectionEditDialog::onAccepted);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &ConnectionEditDialog::reject);
    connect(m_method, qOverload<int>(&QComboBox::currentIndexChanged),
            this,     &ConnectionEditDialog::onMethodChanged);

    populate();
}

// ---------------------------------------------------------------------------
// Tab builders
// ---------------------------------------------------------------------------

QWidget *ConnectionEditDialog::makeGeneralTab()
{
    auto *w      = new QWidget;
    auto *layout = new QFormLayout(w);

    m_name     = new QLineEdit;
    m_group    = new QComboBox;
    m_method   = new QComboBox;
    m_host     = new QLineEdit;
    m_port     = new QSpinBox;
    m_username = new QLineEdit;

    m_port->setRange(1, 65535);
    m_port->setValue(22);

    for (auto *m : allMethods())
        m_method->addItem(m->name(), m->id());

    // Populate groups — first item is "/ (root)" with empty uuid
    m_group->addItem("/ (root)", QString());
    for (const Group &g : m_manager->groups())
        m_group->addItem(g.name, g.uuid);

    // Auth method selection
    m_rbPassword = new QRadioButton("Password");
    m_rbKey      = new QRadioButton("Private key");
    m_rbAgent    = new QRadioButton("SSH agent");
    m_rbPassword->setChecked(true);

    auto *authBtnGroup = new QButtonGroup(this);
    authBtnGroup->addButton(m_rbPassword, 0);
    authBtnGroup->addButton(m_rbKey,      1);
    authBtnGroup->addButton(m_rbAgent,    2);

    auto *authRadioRow = new QWidget;
    auto *authRadioLayout = new QHBoxLayout(authRadioRow);
    authRadioLayout->setContentsMargins(0, 0, 0, 0);
    authRadioLayout->addWidget(m_rbPassword);
    authRadioLayout->addWidget(m_rbKey);
    authRadioLayout->addWidget(m_rbAgent);
    authRadioLayout->addStretch();

    // Stacked pages per auth type
    m_authStack = new QStackedWidget;

    // Page 0: password
    auto *passwordPage = new QWidget;
    auto *passwordLayout = new QFormLayout(passwordPage);
    passwordLayout->setContentsMargins(0, 0, 0, 0);
    m_password = new PasswordField;
    passwordLayout->addRow("Password:", m_password);
    m_tryDefaultKeys = new QCheckBox(tr("Try default SSH keys first"));
    m_tryDefaultKeys->setObjectName("tryDefaultKeys");
    m_tryDefaultKeys->setToolTip(tr("Try default SSH identities, including the local agent, before using the saved password. This does not enable agent forwarding."));
    m_tryDefaultKeys->setChecked(m_conn.authType == "auto");
    passwordLayout->addRow(m_tryDefaultKeys);

    // Saved external password profiles still resolve and can be edited.
    if (m_conn.authType == "password" && !m_conn.credentialProviderId.isEmpty()) {
        m_passwordProviderId = m_conn.credentialProviderId;
        m_passwordReference = new QLineEdit(m_conn.credentialReference);
        const auto *provider = credentialProvider(m_passwordProviderId);
        if (provider)
            m_passwordReference->setPlaceholderText(provider->referencePlaceholder());

        auto *useLocal = new QPushButton("Use local password");
        passwordLayout->addRow("Secret reference:", m_passwordReference);
        passwordLayout->addRow(useLocal);
        passwordLayout->setRowVisible(m_password, false);
        m_tryDefaultKeys->hide();
        connect(useLocal, &QPushButton::clicked, this, [this, passwordLayout, useLocal] {
            m_passwordProviderId.clear();
            passwordLayout->setRowVisible(m_passwordReference, false);
            passwordLayout->setRowVisible(useLocal, false);
            passwordLayout->setRowVisible(m_password, true);
            m_tryDefaultKeys->setVisible(m_method->currentData() == "ssh");
            m_password->setFocus();
        });
    }
    m_authStack->addWidget(passwordPage);

    // Page 1: private key
    auto *keyPage = new QWidget;
    auto *keyLayout = new QFormLayout(keyPage);
    keyLayout->setContentsMargins(0, 0, 0, 0);
    m_originalKeyPath = m_conn.privateKeyPath.trimmed();
    if (m_conn.authType == "key" && !m_conn.credentialProviderId.isEmpty()) {
        m_keyProviderId = m_conn.credentialProviderId;
        m_savedKeyReference = m_conn.credentialReference;
    } else {
        for (auto *provider : credentialProviders()) {
            if (privateKeyProvider(provider)) {
                m_keyProviderId = provider->id();
                break;
            }
        }
    }

    auto *storageRow = new QWidget;
    auto *storageLayout = new QHBoxLayout(storageRow);
    storageLayout->setContentsMargins(0, 0, 0, 0);
    auto *keepLocal = new QRadioButton("Keep key local");
    m_useExternalKey = new QRadioButton("Use external storage");
    storageLayout->addWidget(keepLocal);
    storageLayout->addWidget(m_useExternalKey);
    storageLayout->addStretch();
    m_useExternalKey->setEnabled(!m_keyProviderId.isEmpty());
    if (m_savedKeyReference.isEmpty())
        keepLocal->setChecked(true);
    else
        m_useExternalKey->setChecked(true);

    auto *pathRow = new QWidget;
    auto *pathLayout = new QHBoxLayout(pathRow);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    m_keyPath = new QLineEdit;
    auto *browse = new QPushButton("Browse…");
    pathLayout->addWidget(m_keyPath);
    pathLayout->addWidget(browse);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, "Select private key",
            m_keyPath->text().isEmpty() ? QDir::homePath() + "/.ssh" : m_keyPath->text());
        if (!path.isEmpty()) {
            m_keyFileChanged = true;
            m_keyPath->setText(path);
        }
    });
    const auto updateKeyHint = [this] {
        m_keyPath->setPlaceholderText(m_useExternalKey->isChecked() && !m_savedKeyReference.isEmpty()
            ? QStringLiteral("Key saved in external storage") : QString());
    };
    connect(m_useExternalKey, &QRadioButton::toggled, this, updateKeyHint);
    updateKeyHint();
    keyLayout->addRow(storageRow);
    keyLayout->addRow("Private key file:", pathRow);
    m_authStack->addWidget(keyPage);

    // Page 2: agent (no extra input needed)
    m_authStack->addWidget(new QLabel("SSH agent forwarding enabled"));

    connect(authBtnGroup, &QButtonGroup::idClicked,
            m_authStack,  &QStackedWidget::setCurrentIndex);

    layout->addRow("Name:",     m_name);
    layout->addRow("Group:",    m_group);
    layout->addRow("Method:",   m_method);
    layout->addRow("Host:",     m_host);
    layout->addRow("Port:",     m_port);
    layout->addRow("Username:", m_username);
    layout->addRow("Auth:",     authRadioRow);
    layout->addRow(m_authStack);

    return w;
}

QWidget *ConnectionEditDialog::makeTerminalTab()
{
    auto *w      = new QWidget;
    auto *layout = new QFormLayout(w);

    m_fontFamily  = new QLineEdit;
    m_fontSize    = new QSpinBox;
    m_colorScheme = new QComboBox;
    m_unlimitedSb = new QCheckBox("Unlimited scrollback");
    m_sbLines     = new QSpinBox;

    m_fontSize->setRange(6, 72);
    m_fontSize->setValue(12);
    m_sbLines->setRange(100, 1000000);
    m_sbLines->setValue(5000);

    // Populate colour schemes from TerminalWidget
    for (const QString &cs : TerminalWidget::availableColorSchemes())
        m_colorScheme->addItem(cs);

    layout->addRow("Font family:", m_fontFamily);
    layout->addRow("Font size:",   m_fontSize);
    layout->addRow("Color scheme:", m_colorScheme);
    layout->addRow(m_unlimitedSb);
    layout->addRow("Scrollback lines:", m_sbLines);

    connect(m_unlimitedSb, &QCheckBox::toggled,
            m_sbLines, &QSpinBox::setDisabled);

    return w;
}

QWidget *ConnectionEditDialog::makeNotesTab()
{
    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    m_notes = new QTextEdit;
    l->addWidget(m_notes);
    return w;
}

// ---------------------------------------------------------------------------
// Populate / collect
// ---------------------------------------------------------------------------

void ConnectionEditDialog::populate()
{
    m_name->setText(m_conn.name);
    const int gi = m_group->findData(m_conn.parentGroupUuid);
    m_group->setCurrentIndex(gi >= 0 ? gi : 0);
    m_host->setText(m_conn.host);
    m_port->setValue(m_conn.port);
    m_username->setText(m_conn.username);

    // Auth
    if (m_conn.authType == "key") {
        m_rbKey->setChecked(true);
        m_authStack->setCurrentIndex(1);
    } else if (m_conn.authType == "agent") {
        m_rbAgent->setChecked(true);
        m_authStack->setCurrentIndex(2);
    } else {
        m_rbPassword->setChecked(true);
        m_authStack->setCurrentIndex(0);
    }
    m_password->setText(m_conn.password);
    m_keyPath->setText(m_conn.privateKeyPath);
    m_notes->setPlainText(m_conn.notes);

    m_fontFamily->setText(m_conn.fontFamily);
    m_fontSize->setValue(m_conn.fontSize > 0 ? m_conn.fontSize : 12);
    m_unlimitedSb->setChecked(m_conn.unlimitedScrollback);
    m_sbLines->setValue(m_conn.scrollbackLines > 0 ? m_conn.scrollbackLines : 5000);

    const QString scheme = m_conn.colorScheme.isEmpty() ? "Linux" : m_conn.colorScheme;
    if (m_colorScheme->findText(scheme) < 0)
        m_colorScheme->addItem(scheme);
    m_colorScheme->setCurrentText(scheme);

    // Select method
    const int mi = m_method->findData(m_conn.method);
    if (mi >= 0) m_method->setCurrentIndex(mi);
    onMethodChanged(m_method->currentIndex());
    m_port->setValue(m_conn.port);

    // Write method-specific options
    if (m_method->currentIndex() < allMethods().size()) {
        allMethods().at(m_method->currentIndex())
            ->writeToWidget(m_conn, m_methodStack->currentWidget());
    }
}

void ConnectionEditDialog::collect()
{
    m_conn.name           = m_name->text().trimmed();
    m_conn.parentGroupUuid = m_group->currentData().toString();
    m_conn.host           = m_host->text().trimmed();
    m_conn.port           = m_port->value();
    m_conn.username       = m_username->text().trimmed();

    m_conn.credentialProviderId.clear();
    m_conn.credentialReference.clear();
    if (m_rbKey->isChecked()) {
        m_conn.authType = "key";
        if (m_useExternalKey->isChecked()) {
            m_conn.credentialProviderId = m_keyProviderId;
            m_conn.credentialReference = m_savedKeyReference;
        }
        m_conn.privateKeyPath = m_keyPath->text().trimmed();
        m_conn.password.clear();
        m_conn.useAgent      = false;
    } else if (m_rbAgent->isChecked()) {
        m_conn.authType      = "agent";
        m_conn.useAgent      = true;
        m_conn.password.clear();
        m_conn.privateKeyPath.clear();
    } else {
        m_conn.authType = m_tryDefaultKeys->isChecked() && m_passwordProviderId.isEmpty()
            && m_method->currentData() == "ssh" ? "auto" : "password";
        m_conn.credentialProviderId = m_passwordProviderId;
        if (m_passwordProviderId.isEmpty()) {
            m_conn.password = m_password->text();
        } else {
            m_conn.credentialReference = m_passwordReference->text().trimmed();
            m_conn.password.clear();
        }
        m_conn.privateKeyPath.clear();
        m_conn.useAgent      = false;
    }
    m_conn.notes          = m_notes->toPlainText();

    m_conn.fontFamily          = m_fontFamily->text().trimmed();
    m_conn.fontSize            = m_fontSize->value();
    m_conn.colorScheme         = m_colorScheme->currentText();
    m_conn.unlimitedScrollback = m_unlimitedSb->isChecked();
    m_conn.scrollbackLines     = m_sbLines->value();

    const int mi = m_method->currentIndex();
    if (mi >= 0 && mi < allMethods().size()) {
        m_conn.method = allMethods().at(mi)->id();
        allMethods().at(mi)->readFromWidget(m_methodStack->currentWidget(), m_conn);
    }
}

void ConnectionEditDialog::uploadPrivateKey()
{
    auto *provider = privateKeyProvider(credentialProvider(m_keyProviderId));
    if (!provider) {
        QMessageBox::warning(this, "Could not save key", "The external key storage provider is unavailable.");
        return;
    }

    QFile file(m_conn.privateKeyPath);
    if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "Could not save key", "Choose a private key file that MOST Terminal can read.");
        m_keyPath->setFocus();
        return;
    }
    auto key = file.read(SessionKeyAgent::maxKeyBytes + 1);
    if (file.error() != QFileDevice::NoError || !SessionKeyAgent::isPrivateKey(key)) {
        QMessageBox::warning(this, "Could not save key", "Choose a supported SSH private key file.");
        return;
    }

    m_tabs->setEnabled(false);
    m_buttons->setEnabled(false);
    auto *watcher = new QFutureWatcher<PrivateKeyUploadResult>(this);
    connect(watcher, &QFutureWatcher<PrivateKeyUploadResult>::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_tabs->setEnabled(true);
        m_buttons->setEnabled(true);
        if (watcher->isCanceled())
            return;

        if (watcher->future().resultCount() != 1) {
            QMessageBox::warning(this, "Could not save key", "The provider returned no upload result.");
            return;
        }
        const auto result = watcher->result();
        if (!result.error.isEmpty() || result.reference.isEmpty()) {
            QMessageBox::warning(this, "Could not save key", result.error.isEmpty()
                ? QStringLiteral("The provider returned no key reference.") : result.error);
            return;
        }
        m_conn.credentialReference = result.reference;
        accept();
    });
    watcher->setFuture(provider->createPrivateKey(key, this));
    key.fill('\0');
}

void ConnectionEditDialog::reject()
{
    if (m_buttons->isEnabled())
        QDialog::reject();
}

void ConnectionEditDialog::onMethodChanged(int index)
{
    m_methodStack->setCurrentIndex(index);
    m_tryDefaultKeys->setVisible(m_passwordProviderId.isEmpty() && m_method->currentData() == "ssh");
    if (m_mcp)
        m_tabs->setTabEnabled(m_tabs->indexOf(m_mcp), index >= 0 && index < allMethods().size()
                              && allMethods().at(index)->id() == "ssh");
    if (index >= 0 && index < allMethods().size())
        m_port->setValue(allMethods().at(index)->defaultPort());
}

#ifdef Q_OS_LINUX
void ConnectionEditDialog::setupMcpAccess(DesktopBridge *bridge)
{
    m_mcp->addProfileAccess(m_conn, bridge);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        if (m_tabs->currentWidget() != m_mcp) return;
        QScopedValueRollback restore(m_conn);
        collect();
        m_mcp->reviewProfile(m_conn);
    });
}
#endif

void ConnectionEditDialog::saveMcpSettings() const
{
    if (!m_mcp || result() != Accepted || m_conn.method != "ssh") return;
    m_mcp->save();
#ifdef Q_OS_LINUX
    if (!m_mcp->applyAccess())
        QMessageBox::warning(parentWidget(), tr("MCP access"),
            tr("The connection was saved. Check sharing in Preferences → MCP because the access settings could not be applied."));
#endif
}

void ConnectionEditDialog::onAccepted()
{
    if (!m_buttons->isEnabled())
        return;
    collect();
    if (m_conn.name.isEmpty() || m_conn.host.isEmpty()) {
        // TODO: show inline validation
        return;
    }
#ifdef Q_OS_LINUX
    m_mcp->reviewProfile(m_conn);
#endif
    if (!m_conn.credentialProviderId.isEmpty() && m_conn.method != "ssh" && m_conn.method != "sftp") {
        QMessageBox::warning(this, "External credentials", "Select SSH or SFTP to use external storage.");
        return;
    }
    if (m_conn.authType == "key" && m_useExternalKey->isChecked()
        && (m_savedKeyReference.isEmpty() || m_keyFileChanged || m_conn.privateKeyPath != m_originalKeyPath)) {
        uploadPrivateKey();
        return;
    }
    if (m_conn.authType == "password" && !m_conn.credentialProviderId.isEmpty()
        && m_conn.credentialReference.isEmpty()) {
        QMessageBox::warning(this, "External credentials", "Enter the saved password's secret reference.");
        return;
    }
    accept();
}
