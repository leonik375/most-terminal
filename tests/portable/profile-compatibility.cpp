#include "sync/ProfileMerge.h"

int main()
{
    const QByteArray legacy = R"({
        "format":"bifrost.connection-profiles","version":1,"groups":[],
        "connections":[{"uuid":"fixture","name":"Example","private_key_path":"local-only",
                        "credential_provider":"org.bifrost-cm.kv-v2"}]
    })";
    const auto initial = mergeProfiles(legacy, {}, "{}", {});
    if (!initial.error.isEmpty() || !initial.needsPublish
        || !initial.profiles.contains("bifrost.connection-profiles")
        || !initial.profiles.contains("org.bifrost-cm.kv-v2")
        || initial.profiles.contains("local-only"))
        qFatal("Legacy profile export lost compatibility or leaked a local path");

    const auto again = mergeProfiles(legacy, initial.profiles, initial.state, {});
    if (!again.error.isEmpty() || again.needsPublish || again.profiles != initial.profiles)
        qFatal("Unmodified legacy profiles should sync without changes");
}
