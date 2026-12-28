#include "McpApprovalTab.h"
#include "mcp/Approvals.h"
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>
#ifdef Q_OS_LINUX
#include "core/ConnectionManager.h"
#include "core/SessionManager.h"
#include "mcp/DesktopBridge.h"
#include <QHeaderView>
#include <QCheckBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#endif

McpApprovalTab::McpApprovalTab(const QString &profileId) : m_id(profileId)
{
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(m_id.isEmpty()
        ? tr("These defaults apply to shared SSH profiles unless overridden in the connection editor. Changes apply to the next request, including in active sessions.")
        : tr("These settings apply only to this SSH profile on this device."));
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *group = new QGroupBox(tr("MCP approvals"));
    auto *form = new QFormLayout(group);
    const auto saved = McpApprovals::load(m_id);
    const auto defaults = McpApprovals::load();
    auto addChoice = [&](const QString &label, const QString &name,
                         McpApprovals::Mode value, McpApprovals::Mode fallback) {
        auto *choice = new QComboBox;
        choice->setObjectName(name);
        if (!m_id.isEmpty())
            choice->addItem(fallback == McpApprovals::Ask ? tr("Use default (ask every time)")
                                                         : tr("Use default (allow automatically)"),
                            int(McpApprovals::Inherit));
        choice->addItem(tr("Ask every time"), int(McpApprovals::Ask));
        choice->addItem(tr("Allow automatically"), int(McpApprovals::Automatic));
        choice->setCurrentIndex(choice->findData(int(value)));
        form->addRow(label, choice);
        connect(choice, &QComboBox::currentIndexChanged, this, &McpApprovalTab::updateSummary);
        return choice;
    };
    m_connection = addChoice(tr("Opening connections"), "mcpConnection", saved.connection, defaults.connection);
    m_command = addChoice(tr("Sending commands"), "mcpCommand", saved.command, defaults.command);
    layout->addWidget(group);
    m_summary = new QLabel;
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    layout->addStretch();
    updateSummary();
}

void McpApprovalTab::updateSummary()
{
    const auto defaults = McpApprovals::load();
    auto automatic = [](QComboBox *choice, McpApprovals::Mode fallback) {
        const int mode = choice->currentData().toInt();
        return (mode == McpApprovals::Inherit ? fallback : mode) == McpApprovals::Automatic;
    };
    QStringList notes;
    if (automatic(m_connection, defaults.connection))
        notes << tr("Local MCP clients can open shared connections and read live terminal output without asking.");
    if (automatic(m_command, defaults.command))
        notes << tr("A connected MCP client can run commands with the remote account’s privileges without asking.");
    if (notes.isEmpty()) notes << tr("MOST asks before opening a connection and before sending each input line.");
    m_summary->setText(notes.join(" "));
#ifdef Q_OS_LINUX
    if (m_access) {
        QSignalBlocker block(m_access);
        for (int row = 0; row < m_access->rowCount(); ++row) {
            auto *item = m_access->item(row, 3);
            int open = item->data(Qt::UserRole).toInt();
            int input = item->data(Qt::UserRole + 1).toInt();
            if (open == McpApprovals::Inherit) open = m_connection->currentData().toInt();
            if (input == McpApprovals::Inherit) input = m_command->currentData().toInt();
            QStringList actions;
            if (open == McpApprovals::Automatic) actions << tr("Connections");
            if (input == McpApprovals::Automatic) actions << tr("Commands");
            item->setText(actions.isEmpty() ? tr("None") : actions.join(", "));
        }
    }
#endif
}

void McpApprovalTab::save() const
{
    McpApprovals{McpApprovals::Mode(m_connection->currentData().toInt()),
                 McpApprovals::Mode(m_command->currentData().toInt())}.save(m_id);
}

#ifdef Q_OS_LINUX
void McpApprovalTab::addProfileAccess(const Connection &profile, DesktopBridge *bridge)
{
    m_bridge = bridge;
    auto *group = new QGroupBox(tr("MCP access"));
    auto *box = new QVBoxLayout(group);
    m_target = new QLabel;
    m_target->setTextFormat(Qt::PlainText);
    m_target->setWordWrap(true);
    box->addWidget(m_target);
    m_share = new QCheckBox(tr("Share this connection with local MCP clients"));
    m_permanent = new QCheckBox(tr("Permanent — restore sharing when MOST starts"));
    m_share->setObjectName("mcpShare");
    m_permanent->setObjectName("mcpPermanent");
    box->addWidget(m_share);
    box->addWidget(m_permanent);
    auto *note = new QLabel(tr("Clients can see the profile name and running sessions. Saving a shared profile ends active agent access. Changing the SSH target or authentication resets sharing."));
    note->setWordWrap(true);
    box->addWidget(note);
    static_cast<QVBoxLayout *>(layout())->insertWidget(1, group);
    connect(m_share, &QCheckBox::toggled, this, [this](bool checked) {
        if (!checked) m_permanent->setChecked(false);
    });
    connect(m_permanent, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) m_share->setChecked(true);
    });
    reviewProfile(profile);
    m_share->setChecked(m_share->isEnabled() && bridge->shared().contains(m_id));
    m_permanent->setChecked(m_share->isChecked() && bridge->permanent().contains(m_id));
}

void McpApprovalTab::reviewProfile(const Connection &profile)
{
    if (!m_share) return;
    const bool eligible = SessionManager::agentEligible(profile);
    const QStringList identity{profile.host, QString::number(profile.port), profile.username,
                               profile.authType, profile.privateKeyPath, profile.extraSshOptions};
    if (!eligible || identity != m_identity) m_share->setChecked(false);
    m_identity = identity;
    m_share->setEnabled(eligible);
    m_permanent->setEnabled(eligible);
    m_target->setText(eligible
        ? tr("%1@%2 (port %3)").arg(profile.username, profile.host).arg(profile.port)
        : tr("Sharing requires a direct SSH shell with a host and username, without forwarding, automation, an SSH agent or an external credential provider."));
}

void McpApprovalTab::addAccess(ConnectionManager *profiles, DesktopBridge *bridge)
{
    m_profiles = profiles;
    m_bridge = bridge;
    auto *group = new QGroupBox(tr("MCP access"));
    auto *box = new QVBoxLayout(group);
    auto *intro = new QLabel(tr("Choose Share for this run or Permanent for every startup. "
                                 "Local MCP clients can see shared names and IDs. Changing the list ends active agent access."));
    intro->setWordWrap(true);
    box->addWidget(intro);
    m_access = new QTableWidget(0, 4);
    m_access->setObjectName("mcpAccess");
    m_access->setHorizontalHeaderLabels({tr("Share"), tr("Permanent"), tr("SSH profile"), tr("Automatic approval")});
    m_access->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_access->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_access->verticalHeader()->hide();
    m_access->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_access->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_access->setMinimumHeight(125);
    box->addWidget(m_access, 1);
    m_empty = new QLabel(tr("No eligible profiles. Use a direct SSH connection with a host and username, "
                           "without forwarding or local hooks."));
    m_empty->setWordWrap(true);
    box->addWidget(m_empty);
    m_clear = new QPushButton(tr("Clear all sharing"));
    box->addWidget(m_clear, 0, Qt::AlignLeft);
    connect(m_clear, &QPushButton::clicked, this, [this] {
        for (int row = 0; row < m_access->rowCount(); ++row)
            m_access->item(row, 0)->setCheckState(Qt::Unchecked);
    });
    connect(m_access, &QTableWidget::cellChanged, this, [this](int row, int column) {
        QSignalBlocker block(m_access);
        if (column == 1 && m_access->item(row, 1)->checkState() == Qt::Checked)
            m_access->item(row, 0)->setCheckState(Qt::Checked);
        if (column == 0 && m_access->item(row, 0)->checkState() == Qt::Unchecked)
            m_access->item(row, 1)->setCheckState(Qt::Unchecked);
    });
    auto *outer = static_cast<QVBoxLayout *>(layout());
    outer->insertWidget(outer->count() - 1, group, 1);
    connect(profiles, &ConnectionManager::connectionAdded, this, &McpApprovalTab::populateAccess);
    connect(profiles, &ConnectionManager::connectionUpdated, this, &McpApprovalTab::populateAccess);
    connect(profiles, &ConnectionManager::connectionDeleted, this, &McpApprovalTab::populateAccess);
    connect(profiles, &ConnectionManager::batchImportDone, this, &McpApprovalTab::populateAccess);
    populateAccess();
}

void McpApprovalTab::populateAccess()
{
    QSignalBlocker block(m_access);
    m_access->setRowCount(0);
    for (const auto &profile : m_profiles->connections()) {
        if (!SessionManager::agentEligible(profile)) continue;
        const int row = m_access->rowCount();
        m_access->insertRow(row);
        for (int column : {0, 1}) {
            auto *item = new QTableWidgetItem;
            const bool checked = column ? m_bridge->permanent().contains(profile.uuid)
                                        : m_bridge->shared().contains(profile.uuid);
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            m_access->setItem(row, column, item);
        }
        const auto text = tr("%1 — %2@%3 (port %4)")
            .arg(profile.name, profile.username, profile.host).arg(profile.port);
        auto *name = new QTableWidgetItem(text);
        name->setToolTip(text.toHtmlEscaped());
        name->setData(Qt::UserRole, profile.uuid);
        m_access->setItem(row, 2, name);
        const auto policy = McpApprovals::load(profile.uuid);
        auto *summary = new QTableWidgetItem;
        summary->setData(Qt::UserRole, int(policy.connection));
        summary->setData(Qt::UserRole + 1, int(policy.command));
        m_access->setItem(row, 3, summary);
    }
    const bool empty = m_access->rowCount() == 0;
    m_access->setVisible(!empty);
    m_clear->setVisible(!empty);
    m_empty->setVisible(empty);
    updateSummary();
}

bool McpApprovalTab::applyAccess() const
{
    if (m_share) {
        auto shared = m_bridge->shared();
        auto permanent = m_bridge->permanent();
        if (m_share->isChecked()) shared.insert(m_id);
        else shared.remove(m_id);
        if (m_permanent->isChecked()) permanent.insert(m_id);
        else permanent.remove(m_id);
        if (shared == m_bridge->shared() && permanent == m_bridge->permanent()) return true;
        return m_bridge->configure(shared, permanent);
    }
    if (!m_access) return true;
    QSet<QString> selected, permanent;
    for (int row = 0; row < m_access->rowCount(); ++row) {
        const auto id = m_access->item(row, 2)->data(Qt::UserRole).toString();
        if (m_access->item(row, 0)->checkState() == Qt::Checked) selected.insert(id);
        if (m_access->item(row, 1)->checkState() == Qt::Checked) permanent.insert(id);
    }
    if (selected == m_bridge->shared() && permanent == m_bridge->permanent()) return true;
    return m_bridge->configure(selected, permanent);
}
#endif
