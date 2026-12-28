#pragma once

#include <QByteArray>
#include <QString>
#include <QtPlugin>

class QWidget;

class ProfileSyncContext
{
public:
    virtual ~ProfileSyncContext() = default;

    // Reads a version-1 Bifrost connection archive. The archive may contain passwords.
    virtual QByteArray readProfiles(QString &error) = 0;
    virtual QByteArray readSyncState(const QString &target, QString &error) = 0;

    // Checks the local archive against expectedLocal and uses one SQLite transaction.
    // A validation-only call rolls back. A successful apply also saves the plugin state.
    virtual bool applyProfiles(const QString &target, const QByteArray &expectedLocal,
                               const QByteArray &profiles, const QByteArray &state,
                               bool validateOnly, QString &error) = 0;
};

class ProfileSyncPlugin
{
public:
    virtual ~ProfileSyncPlugin() = default;
    virtual QString id() const = 0;
    virtual QString displayName() const = 0;

    // Called on the GUI thread. Complete synchronization before returning.
    virtual void synchronize(ProfileSyncContext &context, QWidget *parent) = 0;
};

#define BIFROST_PROFILE_SYNC_IID "org.bifrost-cm.ProfileSyncPlugin/1.0"
Q_DECLARE_INTERFACE(ProfileSyncPlugin, BIFROST_PROFILE_SYNC_IID)
