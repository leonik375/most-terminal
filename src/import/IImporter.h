#pragma once

#include <QString>
#include <functional>

class ConnectionManager;

// ---------------------------------------------------------------------------
// IImporter — interface every import plugin must implement.
//
// Built-in importers are registered in ImporterRegistry.
// Future: load third-party importers as QPluginLoader plugins from the
// plugin directory configured in Preferences.
// ---------------------------------------------------------------------------

class IImporter
{
public:
    virtual ~IImporter() = default;

    // Human-readable name shown in the import dialog combo box.
    virtual QString name() const = 0;

    // File dialog filter, e.g. "YAML files (*.yml *.yaml);;All files (*)"
    virtual QString fileFilter() const = 0;

    // Suggested directory to open in the file dialog.
    virtual QString defaultSearchPath() const = 0;

    // Short description / hint shown in the import dialog.
    virtual QString description() const = 0;

    // Progress callback: f(done, total). Called periodically during import.
    using ProgressCallback = std::function<void(int, int)>;

    // Perform the import. Returns number of connections imported, or -1 on error.
    // progress may be empty (no-op).
    virtual int importFile(const QString &path, ConnectionManager *manager,
                           bool includePasswords, ProgressCallback progress = {}) = 0;

    virtual QString lastError() const = 0;
};
