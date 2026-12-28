#pragma once
#include <QDialog>

class ConnectionManager;
class IImporter;
class QCheckBox;
class QComboBox;
class QLabel;
class QProgressBar;

class ImportDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ImportDialog(ConnectionManager *manager, QWidget *parent = nullptr);

private slots:
    void onImporterChanged(int index);
    void onBrowse();
    void onImport();

private:
    IImporter *currentImporter() const;

    ConnectionManager *m_manager     = nullptr;
    QCheckBox         *m_includePasswords = nullptr;
    QComboBox         *m_importerBox = nullptr;
    QLabel            *m_description = nullptr;
    QLabel            *m_pathLabel   = nullptr;
    QProgressBar      *m_progress    = nullptr;
    QString            m_selectedPath;
};
