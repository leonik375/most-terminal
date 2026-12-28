#include "ImportDialog.h"

#include <QCheckBox>
#include "import/ImporterRegistry.h"
#include "import/IImporter.h"
#include "core/ConnectionManager.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QFile>
#include <QProgressBar>
#include <QCoreApplication>

ImportDialog::ImportDialog(ConnectionManager *manager, QWidget *parent)
    : QDialog(parent), m_manager(manager)
{
    setWindowTitle("Import Connections");
    setMinimumWidth(500);

    m_importerBox = new QComboBox;
    for (IImporter *imp : allImporters())
        m_importerBox->addItem(imp->name());

    m_description = new QLabel;
    m_description->setWordWrap(true);

    m_pathLabel = new QLabel("No file selected");
    m_pathLabel->setWordWrap(true);

    auto *browseBtn = new QPushButton("Browse…");
    auto *fileRow   = new QWidget;
    auto *fileLayout = new QHBoxLayout(fileRow);
    fileLayout->setContentsMargins(0, 0, 0, 0);
    fileLayout->addWidget(m_pathLabel, 1);
    fileLayout->addWidget(browseBtn);

    m_progress = new QProgressBar;
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setVisible(false);

    auto *importBtn = new QPushButton("Import");
    importBtn->setDefault(true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    buttons->addButton(importBtn, QDialogButtonBox::AcceptRole);

    auto *form = new QFormLayout;
    m_includePasswords = new QCheckBox("Import saved passwords into the local database");
    m_includePasswords->setChecked(true);
    form->addRow("Format:", m_importerBox);
    form->addRow(m_includePasswords);
    form->addRow(m_description);
    form->addRow("File:", fileRow);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addStretch();
    layout->addWidget(m_progress);
    layout->addWidget(buttons);

    connect(m_importerBox, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &ImportDialog::onImporterChanged);
    connect(browseBtn, &QPushButton::clicked, this, &ImportDialog::onBrowse);
    connect(importBtn, &QPushButton::clicked, this, &ImportDialog::onImport);
    connect(buttons,   &QDialogButtonBox::rejected, this, &QDialog::reject);

    // Trigger initial population
    onImporterChanged(0);
}

IImporter *ImportDialog::currentImporter() const
{
    const int i = m_importerBox->currentIndex();
    const auto &list = allImporters();
    return (i >= 0 && i < list.size()) ? list[i] : nullptr;
}

void ImportDialog::onImporterChanged(int /*index*/)
{
    IImporter *imp = currentImporter();
    if (!imp) return;

    m_description->setText(imp->description());

    // Pre-fill path if the default file exists
    const QString candidate = imp->defaultSearchPath();
    // Check for common filenames in the default path
    for (const QString &name : {"asbru.yml", "asbru.yaml", "connections.yml"}) {
        const QString full = candidate + "/" + name;
        if (QFile::exists(full)) {
            m_selectedPath = full;
            m_pathLabel->setText(full);
            return;
        }
    }
    m_selectedPath.clear();
    m_pathLabel->setText("No file selected");
}

void ImportDialog::onBrowse()
{
    IImporter *imp = currentImporter();
    if (!imp) return;

    const QString f = QFileDialog::getOpenFileName(
        this, "Select file to import",
        imp->defaultSearchPath(),
        imp->fileFilter());
    if (!f.isEmpty()) {
        m_selectedPath = f;
        m_pathLabel->setText(f);
    }
}

void ImportDialog::onImport()
{
    IImporter *imp = currentImporter();
    if (!imp) return;

    if (m_selectedPath.isEmpty()) {
        QMessageBox::warning(this, "No file", "Please select a file first.");
        return;
    }

    m_progress->setValue(0);
    m_progress->setVisible(true);

    const int count = imp->importFile(m_selectedPath, m_manager, m_includePasswords->isChecked(),
        [this](int done, int total) {
            if (total > 0)
                m_progress->setValue(done * 100 / total);
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        });

    m_progress->setVisible(false);

    if (count < 0) {
        QMessageBox::critical(this, "Import failed", imp->lastError());
    } else {
        QMessageBox::information(this, "Import complete",
            QString("Successfully imported %1 connection(s).").arg(count));
        accept();
    }
}
