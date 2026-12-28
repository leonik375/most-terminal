#include "ProfileSyncPlugins.h"
#include "ProfileSyncPlugin.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonObject>
#include <QPluginLoader>
#include <QSet>

const QList<ProfileSyncPlugin *> &profileSyncPlugins()
{
    static const auto stores = [] {
        QList<ProfileSyncPlugin *> result;
        QSet<QString> ids;
        const QDir directory(QCoreApplication::applicationDirPath() + "/profile-sync");
        for (const QFileInfo &file : directory.entryInfoList(QDir::Files, QDir::Name)) {
            auto *loader = new QPluginLoader(file.absoluteFilePath(), QCoreApplication::instance());
            if (loader->metaData().value("IID").toString() != BIFROST_PROFILE_SYNC_IID) {
                delete loader;
                continue;
            }

            auto *store = qobject_cast<ProfileSyncPlugin *>(loader->instance());
            if (!store || store->id().isEmpty() || ids.contains(store->id())) {
                qWarning("Could not register profile sync plugin: %s", qPrintable(file.fileName()));
                delete loader;
                continue;
            }

            ids.insert(store->id());
            result.append(store);
        }
        return result;
    }();
    return stores;
}
