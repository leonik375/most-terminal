#pragma once
#include "IImporter.h"

// Imports groups and connections from an Ásbrú Connection Manager asbru.yml file.

class AsbruImporter : public IImporter
{
public:
    QString name()              const override;
    QString fileFilter()        const override;
    QString defaultSearchPath() const override;
    QString description()       const override;

    int     importFile(const QString &path, ConnectionManager *manager,
                       bool includePasswords, ProgressCallback progress = {}) override;
    QString lastError()         const override { return m_lastError; }

private:
    QString m_lastError;
};
