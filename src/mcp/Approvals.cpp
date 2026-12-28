#include "Approvals.h"
#include <QSettings>

namespace {
QString group(const QString &id)
{
    if (id.isEmpty()) return QStringLiteral("mcp/defaults");
    return "mcp/profiles/" + QString::fromLatin1(id.toUtf8().toHex());
}
}

McpApprovals McpApprovals::load(const QString &profileId)
{
    QSettings settings;
    settings.beginGroup(group(profileId));
    auto read = [&](const QString &key) {
        if (!profileId.isEmpty() && !settings.contains(key)) return Inherit;
        return settings.value(key).toString() == "automatic" ? Automatic : Ask;
    };
    return {read("connection"), read("command")};
}

McpApprovals McpApprovals::effective(const QString &profileId)
{
    auto result = load(profileId);
    if (result.connection == Inherit || result.command == Inherit) {
        const auto defaults = load();
        if (result.connection == Inherit) result.connection = defaults.connection;
        if (result.command == Inherit) result.command = defaults.command;
    }
    return result;
}

void McpApprovals::save(const QString &profileId) const
{
    QSettings settings;
    settings.beginGroup(group(profileId));
    auto write = [&](const QString &key, Mode mode) {
        if (mode == Inherit) settings.remove(key);
        else settings.setValue(key, mode == Automatic ? "automatic" : "ask");
    };
    write("connection", connection);
    write("command", command);
}
