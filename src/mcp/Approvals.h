#pragma once

#include <QString>

// Local to this desktop. Never import approval grants from the profile database.
struct McpApprovals {
    enum Mode { Inherit, Ask, Automatic };
    Mode connection = Inherit;
    Mode command = Inherit;

    static McpApprovals load(const QString &profileId = {});
    static McpApprovals effective(const QString &profileId);
    void save(const QString &profileId = {}) const;
};
