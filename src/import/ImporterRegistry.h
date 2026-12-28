#pragma once

#include <QList>

class IImporter;

// Returns the list of all built-in importers.
// Future: also loads QPluginLoader plugins from the configured plugin directory.
const QList<IImporter *> &allImporters();
