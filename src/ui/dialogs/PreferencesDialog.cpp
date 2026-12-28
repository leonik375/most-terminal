#include "ui/PasswordField.h"
#include "PreferencesDialog.h"
#include "McpApprovalTab.h"
#include "db/Database.h"
#include "core/DiagnosticLog.h"
#include <QMetaEnum>
#include <QFileInfo>
#include <QDir>

#include "ui/TerminalWidget.h"

#include <QTabWidget>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QPushButton>
#include <QTableWidget>
#include <QHeaderView>
#include <QLabel>
#include <QGroupBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QSettings>
#include <QMessageBox>

PreferencesDialog::PreferencesDialog(Database *db, QWidget *parent)
    : QDialog(parent), m_db(db)
{
    setWindowTitle("Preferences");
    setMinimumSize(620, 480);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(makeGeneralTab(),           "Main Options");
    m_tabs->addTab(makeTerminalTab(),          "Terminal Options");
#ifdef Q_OS_LINUX
    m_tabs->addTab(m_mcp = new McpApprovalTab, tr("MCP"));
#endif
    m_tabs->addTab(makeNetworkTab(),           "Network Settings");
    m_tabs->addTab(makeDiagnosticsTab(),       tr("Diagnostics"));
    m_tabs->addTab(makeVariablesTab(),         "Global Variables");
    m_tabs->addTab(makeStubTab("Global common local commands — coming soon"),  "Local Commands");
    m_tabs->addTab(makeStubTab("Global Expect rules — coming soon"),           "Remote Commands");
    m_tabs->addTab(makeStubTab("KeePass integration — coming soon"),           "KeePass Integration");
    m_tabs->addTab(makeStubTab("Keybindings — coming soon"),                   "Keybindings");

    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::onAccepted);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    populate();
}

// ---------------------------------------------------------------------------
// Tab builders
// ---------------------------------------------------------------------------

QWidget *PreferencesDialog::makeGeneralTab()
{
    auto *w = new QWidget;
    auto *layout = new QVBoxLayout(w);

    // Database group
    auto *dbGroup  = new QGroupBox("Database");
    auto *dbLayout = new QFormLayout(dbGroup);

    m_dbPath = new QLineEdit;
    m_dbPath->setPlaceholderText(QFileInfo(QSettings().fileName()).absoluteDir().filePath("most.db"));
    auto *browseBtn = new QPushButton("…");
    browseBtn->setFixedWidth(32);
    auto *dbRow = new QWidget;
    auto *dbRowLayout = new QHBoxLayout(dbRow);
    dbRowLayout->setContentsMargins(0, 0, 0, 0);
    dbRowLayout->addWidget(m_dbPath);
    dbRowLayout->addWidget(browseBtn);
    dbLayout->addRow("Path:", dbRow);
    dbLayout->addRow(new QLabel(
        "Leave blank for the default database. Protect this file if you save passwords.\n"
        "Change takes effect on next launch."));

    connect(browseBtn, &QPushButton::clicked, this, &PreferencesDialog::onBrowseDb);

    // Window group
    auto *winGroup  = new QGroupBox("Main Window");
    auto *winLayout = new QFormLayout(winGroup);

    m_tabPosition = new QComboBox;
    m_tabPosition->addItem("Top",    "top");
    m_tabPosition->addItem("Bottom", "bottom");
    m_tabPosition->addItem("Left",   "left");
    m_tabPosition->addItem("Right",  "right");

    m_startMinimized = new QCheckBox("Start minimized to tray");

    winLayout->addRow("Tab position:", m_tabPosition);
    winLayout->addRow(m_startMinimized);

    layout->addWidget(dbGroup);
    layout->addWidget(winGroup);
    layout->addStretch();
    return w;
}

QWidget *PreferencesDialog::makeDiagnosticsTab()
{
    auto *tab = new QWidget;
    auto *layout = new QFormLayout(tab);
    m_logLevel = new QComboBox;
    m_logLevel->addItem(tr("Off"), "Off");
    m_logLevel->addItem(tr("Errors only"), "Error");
    m_logLevel->addItem(tr("Info — session activity and errors"), "Info");
    m_logLevel->addItem(tr("Debug — all session transitions"), "Debug");
    layout->addRow(tr("Log level"), m_logLevel);
    auto *path = new QLineEdit(DiagnosticLog::defaultPath());
    path->setReadOnly(true);
    layout->addRow(tr("Log file"), path);
    auto *note = new QLabel(tr("Logs contain UTC timestamps, session IDs, owner type, state, "
                               "duration and error codes. Commands, terminal output, hostnames "
                               "and credentials are excluded. MOST keeps up to three backups "
                               "of 1 MiB each. Turning logging off leaves existing files in place."));
    note->setWordWrap(true);
    layout->addRow(note);
    return tab;
}

QWidget *PreferencesDialog::makeTerminalTab()
{
    auto *w      = new QWidget;
    auto *layout = new QFormLayout(w);

    m_colorScheme = new QComboBox;
    for (const QString &cs : TerminalWidget::availableColorSchemes())
        m_colorScheme->addItem(cs);

    m_fontFamily  = new QLineEdit;
    m_fontFamily->setPlaceholderText("system default");
    m_fontSize    = new QSpinBox;
    m_fontSize->setRange(6, 72);
    m_fontSize->setValue(12);

    m_unlimitedSb = new QCheckBox("Unlimited scrollback");
    m_sbLines     = new QSpinBox;
    m_sbLines->setRange(100, 1000000);
    m_sbLines->setValue(5000);

    connect(m_unlimitedSb, &QCheckBox::toggled,
            m_sbLines,     &QSpinBox::setDisabled);

    layout->addRow("Default color scheme:", m_colorScheme);
    layout->addRow("Font family:",          m_fontFamily);
    layout->addRow("Font size:",            m_fontSize);
    layout->addRow(m_unlimitedSb);
    layout->addRow("Scrollback lines:",     m_sbLines);

    return w;
}

QWidget *PreferencesDialog::makeNetworkTab()
{
    auto *w = new QWidget;
    auto *layout = new QVBoxLayout(w);

    auto *group  = new QGroupBox("Default Proxy");
    auto *form   = new QFormLayout(group);

    m_proxyType = new QComboBox;
    m_proxyType->addItem("None",   "none");
    m_proxyType->addItem("SOCKS5", "socks5");
    m_proxyType->addItem("HTTP",   "http");

    m_proxyHost = new QLineEdit;
    m_proxyPort = new QSpinBox;
    m_proxyPort->setRange(1, 65535);
    m_proxyPort->setValue(1080);
    m_proxyUser = new QLineEdit;
    m_proxyPass = new PasswordField;

    auto *optionsWidget = new QWidget;
    auto *optionsForm   = new QFormLayout(optionsWidget);
    optionsForm->setContentsMargins(0, 0, 0, 0);
    optionsForm->addRow("Host:", m_proxyHost);
    optionsForm->addRow("Port:", m_proxyPort);
    optionsForm->addRow("User:", m_proxyUser);
    optionsForm->addRow("Password:", m_proxyPass);

    connect(m_proxyType, &QComboBox::currentIndexChanged, this,
            [optionsWidget, this](int) {
                optionsWidget->setEnabled(m_proxyType->currentData().toString() != "none");
            });

    form->addRow("Type:", m_proxyType);
    form->addRow(optionsWidget);

    layout->addWidget(group);
    layout->addStretch();
    return w;
}

QWidget *PreferencesDialog::makeVariablesTab()
{
    auto *w      = new QWidget;
    auto *layout = new QVBoxLayout(w);

    layout->addWidget(new QLabel(
        "Global variables can be referenced in any connection field as {VAR_NAME}."));

    m_varTable = new QTableWidget(0, 2);
    m_varTable->setHorizontalHeaderLabels({"Variable name", "Value"});
    m_varTable->horizontalHeader()->setStretchLastSection(true);
    m_varTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_varTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_varTable->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);

    auto *addBtn = new QPushButton("Add");
    auto *delBtn = new QPushButton("Delete");
    auto *btnRow = new QHBoxLayout;
    btnRow->addWidget(addBtn);
    btnRow->addWidget(delBtn);
    btnRow->addStretch();

    connect(addBtn, &QPushButton::clicked, this, &PreferencesDialog::onAddVariable);
    connect(delBtn, &QPushButton::clicked, this, &PreferencesDialog::onDeleteVariable);

    layout->addWidget(m_varTable);
    layout->addLayout(btnRow);
    return w;
}

QWidget *PreferencesDialog::makeStubTab(const QString &text)
{
    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    auto *lbl = new QLabel(text);
    lbl->setAlignment(Qt::AlignCenter);
    lbl->setStyleSheet("color: gray;");
    l->addWidget(lbl);
    return w;
}

// ---------------------------------------------------------------------------
// Populate / save
// ---------------------------------------------------------------------------

void PreferencesDialog::populate()
{
    QSettings s;

    // General
    const auto levels = QMetaEnum::fromType<DiagnosticLog::Level>();
    const auto level = levels.valueToKey(static_cast<int>(DiagnosticLog::configuredLevel()));
    m_logLevel->setCurrentIndex(m_logLevel->findData(QString::fromLatin1(level)));
    m_dbPath->setText(s.value("database/path").toString());
    const int tabPos = m_tabPosition->findData(s.value("window/tabPosition", "top").toString());
    m_tabPosition->setCurrentIndex(tabPos >= 0 ? tabPos : 0);
    m_startMinimized->setChecked(s.value("window/startMinimized", false).toBool());

    // Terminal
    const QString scheme = s.value("terminal/colorScheme", "Linux").toString();
    if (m_colorScheme->findText(scheme) < 0)
        m_colorScheme->addItem(scheme);
    m_colorScheme->setCurrentText(scheme);
    m_fontFamily->setText(s.value("terminal/fontFamily").toString());
    m_fontSize->setValue(s.value("terminal/fontSize", 12).toInt());
    m_unlimitedSb->setChecked(s.value("terminal/unlimitedScrollback", false).toBool());
    m_sbLines->setValue(s.value("terminal/scrollbackLines", 5000).toInt());
    m_sbLines->setDisabled(m_unlimitedSb->isChecked());

    // Network
    const int pt = m_proxyType->findData(s.value("network/proxyType", "none").toString());
    m_proxyType->setCurrentIndex(pt >= 0 ? pt : 0);
    m_proxyHost->setText(s.value("network/proxyHost").toString());
    m_proxyPort->setValue(s.value("network/proxyPort", 1080).toInt());
    m_proxyUser->setText(s.value("network/proxyUser").toString());
    m_proxyPass->setText(s.value("network/proxyPass").toString());

    // Global Variables
    if (m_db) {
        const auto vars = m_db->allGlobalVariables();
        m_varTable->setRowCount(vars.size());
        int row = 0;
        for (auto it = vars.begin(); it != vars.end(); ++it, ++row) {
            m_varTable->setItem(row, 0, new QTableWidgetItem(it.key()));
            m_varTable->setItem(row, 1, new QTableWidgetItem(it.value()));
        }
    }
}

void PreferencesDialog::save()
{
    if (m_mcp) m_mcp->save();
    QSettings s;

    // General
    s.setValue("diagnostics/level", m_logLevel->currentData());
    s.setValue("database/path",        m_dbPath->text().trimmed());
    s.setValue("window/tabPosition",   m_tabPosition->currentData().toString());
    s.setValue("window/startMinimized",m_startMinimized->isChecked());

    // Terminal
    s.setValue("terminal/colorScheme",       m_colorScheme->currentText());
    s.setValue("terminal/fontFamily",         m_fontFamily->text().trimmed());
    s.setValue("terminal/fontSize",           m_fontSize->value());
    s.setValue("terminal/unlimitedScrollback",m_unlimitedSb->isChecked());
    s.setValue("terminal/scrollbackLines",    m_sbLines->value());

    // Network
    s.setValue("network/proxyType", m_proxyType->currentData().toString());
    s.setValue("network/proxyHost", m_proxyHost->text().trimmed());
    s.setValue("network/proxyPort", m_proxyPort->value());
    s.setValue("network/proxyUser", m_proxyUser->text().trimmed());
    s.setValue("network/proxyPass", m_proxyPass->text());

    // Global Variables
    if (m_db) {
        // Clear all then re-save from table
        for (int row = 0; row < m_varTable->rowCount(); ++row) {
            auto *nameItem = m_varTable->item(row, 0);
            auto *valItem  = m_varTable->item(row, 1);
            if (!nameItem || nameItem->text().trimmed().isEmpty()) continue;
            m_db->setGlobalVariable(nameItem->text().trimmed(),
                                    valItem ? valItem->text() : QString());
        }
    }
}

// ---------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------

#ifdef Q_OS_LINUX
void PreferencesDialog::setupMcpAccess(ConnectionManager *profiles, DesktopBridge *bridge, bool openTab)
{
    m_mcp->addAccess(profiles, bridge);
    if (openTab) m_tabs->setCurrentWidget(m_mcp);
}
#endif

void PreferencesDialog::onAccepted()
{
#ifdef Q_OS_LINUX
    if (!m_mcp->applyAccess()) {
        m_tabs->setCurrentWidget(m_mcp);
        QMessageBox::warning(this, tr("MCP access"), tr("Could not apply MCP access. Check your settings "
            "and whether another MOST window is sharing profiles."));
        return;
    }
#endif
    save();
    accept();
}

void PreferencesDialog::onBrowseDb()
{
    const QString f = QFileDialog::getSaveFileName(
        this, "Select database file", m_dbPath->text(),
        "SQLite database (*.db)");
    if (!f.isEmpty())
        m_dbPath->setText(f);
}

void PreferencesDialog::onAddVariable()
{
    const int row = m_varTable->rowCount();
    m_varTable->insertRow(row);
    m_varTable->setItem(row, 0, new QTableWidgetItem("NEW_VAR"));
    m_varTable->setItem(row, 1, new QTableWidgetItem(""));
    m_varTable->editItem(m_varTable->item(row, 0));
}

void PreferencesDialog::onDeleteVariable()
{
    const int row = m_varTable->currentRow();
    if (row >= 0)
        m_varTable->removeRow(row);
}
