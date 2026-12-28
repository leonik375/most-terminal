#pragma once

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>

struct ProfileMergeResult {
    QByteArray profiles;
    QByteArray state;
    bool needsPublish = false;
    QString error;
};

using ResolveProfileConflict = std::function<std::optional<bool>(
    const QString &kind, const QString &localName, const QString &remoteName)>;

// An empty remote archive represents a target that has never been published.
// A result with no profiles and no error means the user canceled a conflict.
ProfileMergeResult mergeProfiles(const QByteArray &local, const QByteArray &remote,
                                 const QByteArray &state, const ResolveProfileConflict &resolve);
