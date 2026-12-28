add_library(most-ssh STATIC
    core/SessionOutput.h
    core/SessionLifecycle.cpp
    core/LibsshSession.cpp
    core/Sftp.cpp
    core/SshForwarding.cpp
    methods/SshOptions.cpp
)
target_include_directories(most-ssh PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(most-ssh PUBLIC most-platform Qt6::Core ssh)

target_compile_definitions(most-ssh PRIVATE BIFROST_LIBSSH_SERVER_CALLBACKS=$<BOOL:${BIFROST_LIBSSH_SERVER_CALLBACKS}>)

if(NOT MOST_BUILD_DESKTOP)
    return()
endif()

qt_add_executable(most-terminal main.cpp ../assets/assets.qrc)
add_library(most-core STATIC
    # Core
    core/Connection.h
    core/DiagnosticLog.cpp
    core/ConnectionManager.h
    core/ConnectionManager.cpp
    mcp/Approvals.cpp
    ui/dialogs/McpApprovalTab.cpp
    core/AgentSession.h
    core/SessionManager.cpp
    core/SessionManager.h
    core/Session.h
    core/Session.cpp
    core/SessionKeyAgent.h
    core/SessionKeyAgent.cpp
    core/SshProxy.cpp
    core/ExpectEngine.h
    core/ExpectEngine.cpp
    core/ClusterManager.h
    core/ClusterManager.cpp
    # Database and profile sync host
    db/Database.h
    db/Database.cpp
    db/ConnectionProfiles.cpp
    sync/ProfileSyncPlugin.h
    sync/ProfileSyncPlugins.h
    sync/ProfileSyncPlugins.cpp
    # Methods
    methods/BaseMethod.h
    methods/SshMethod.h
    methods/SshMethod.cpp
    methods/SftpMethod.h
    methods/SftpMethod.cpp
    methods/TelnetMethod.h
    methods/TelnetMethod.cpp
    # UI
    ui/MainWindow.h
    ui/MainWindow.cpp
    ui/ConnectionTree.h
    ui/ConnectionTree.cpp
    ui/TabManager.h
    ui/TabManager.cpp
    ui/SftpBrowser.cpp
    ui/PasswordField.h
    ui/TerminalWidget.h
    ui/dialogs/ConnectionEditDialog.h
    ui/dialogs/ConnectionEditDialog.cpp
    ui/dialogs/PreferencesDialog.h
    ui/dialogs/PreferencesDialog.cpp
    ui/dialogs/ImportDialog.h
    ui/dialogs/ImportDialog.cpp
    # Credential providers
    credentials/CredentialProvider.h
    credentials/CredentialProviders.h
    credentials/CredentialProviders.cpp
    # KeePass
    keepass/KeePassProxy.h
    keepass/KeePassProxy.cpp
    # Import
    import/IImporter.h
    import/ImporterRegistry.h
    import/ImporterRegistry.cpp
    import/AsbruImporter.h
    import/AsbruImporter.cpp
    import/AsbruDecrypt.h
    import/AsbruDecrypt.cpp
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(most-core PRIVATE mcp/DesktopBridge.cpp)
    add_executable(most-mcp mcp/main.cpp)
    target_link_libraries(most-mcp PRIVATE Qt6::Core Qt6::Network)
    target_compile_definitions(most-mcp PRIVATE MOST_VERSION="${PROJECT_VERSION}")
    install(TARGETS most-mcp DESTINATION bin)
endif()

if(WIN32)
    target_sources(most-core PRIVATE ui/WindowsTerminal.cpp platform/ConPty.cpp)
    target_include_directories(most-core PRIVATE ${VTERM_INCLUDE_DIR})
    target_link_libraries(most-core PRIVATE ${VTERM_LIBRARY})
else()
    target_sources(most-core PRIVATE ui/TerminalWidget.cpp)
    target_link_libraries(most-core PRIVATE qtermwidget6)
endif()

target_link_libraries(most-terminal PRIVATE most-core)
target_include_directories(most-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(most-terminal PRIVATE MOST_VERSION="${PROJECT_VERSION}")

target_link_libraries(most-core PUBLIC
    Qt6::Core
    Qt6::Widgets
    Qt6::Sql
    Qt6::Network
    most-ssh
    yaml-cpp::yaml-cpp
)

add_library(bifrost-kv-v2 MODULE credentials/KvV2Provider.cpp storage/KvV2Client.cpp)
target_include_directories(bifrost-kv-v2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bifrost-kv-v2 PRIVATE Qt6::Widgets Qt6::Network)
set_target_properties(bifrost-kv-v2 PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:most-terminal>/credential-providers"
    RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:most-terminal>/credential-providers"
)

install(FILES credentials/CredentialProvider.h DESTINATION include/bifrost-cm)
install(TARGETS bifrost-kv-v2
    LIBRARY DESTINATION bin/credential-providers
    RUNTIME DESTINATION bin/credential-providers
)
install(TARGETS most-terminal DESTINATION bin)

add_library(bifrost-vault-profile-sync MODULE
    sync/KvV2ProfileSync.cpp
    sync/ProfileMerge.cpp
    storage/KvV2Client.cpp
)
target_include_directories(bifrost-vault-profile-sync PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bifrost-vault-profile-sync PRIVATE Qt6::Widgets Qt6::Network)
set_target_properties(bifrost-vault-profile-sync PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:most-terminal>/profile-sync"
    RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:most-terminal>/profile-sync"
)
install(FILES sync/ProfileSyncPlugin.h DESTINATION include/bifrost-cm)
install(TARGETS bifrost-vault-profile-sync
    LIBRARY DESTINATION bin/profile-sync
    RUNTIME DESTINATION bin/profile-sync
)
