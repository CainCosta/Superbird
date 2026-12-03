target_sources(ladybird_impl PRIVATE
    Superbird/Core/Action.h
    Superbird/Core/Confirm.cpp
    Superbird/Core/Confirm.h
    Superbird/Core/Module.h
    Superbird/Core/ModuleRegistry.cpp
    Superbird/Core/ModuleSettings.cpp
    Superbird/Core/ModuleRegistry.h
    Superbird/Core/WindowHost.cpp
    Superbird/Core/WindowHost.h
)

if (SUPERBIRD_MODULE_TREE_TABS)
    # PUBLIC: UI/Qt/Application.h depends on it, so everything that links ladybird_impl must agree.
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_TREE_TABS=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/TreeTabs/TreeTabController.cpp
        Superbird/Modules/TreeTabs/TreeTabController.h
        Superbird/Modules/TreeTabs/TreeTabFilter.cpp
        Superbird/Modules/TreeTabs/TreeTabFilter.h
        Superbird/Modules/TreeTabs/TreeTabModel.cpp
        Superbird/Modules/TreeTabs/TreeTabModel.h
        Superbird/Modules/TreeTabs/TreeTabStore.cpp
        Superbird/Modules/TreeTabs/TreeTabStore.h
        Superbird/Modules/TreeTabs/TreeTabView.cpp
        Superbird/Modules/TreeTabs/TreeTabView.h
        Superbird/Modules/TreeTabs/TreeTabViewAccessible.cpp
        Superbird/Modules/TreeTabs/TreeTabViewAccessible.h
        Superbird/Modules/TreeTabs/TreeTabsActions.cpp
        Superbird/Modules/TreeTabs/TreeTabsActions.h
        Superbird/Modules/TreeTabs/TreeTabsModule.cpp
        Superbird/Modules/TreeTabs/TreeTabsModule.h
    )
endif()

if (SUPERBIRD_MODULE_COMMAND_PALETTE)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_COMMAND_PALETTE=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/CommandPalette/CommandPaletteActions.cpp
        Superbird/Modules/CommandPalette/CommandPaletteActions.h
        Superbird/Modules/CommandPalette/CommandPaletteModule.cpp
        Superbird/Modules/CommandPalette/CommandPaletteModule.h
        Superbird/Modules/CommandPalette/CommandPalettePopover.cpp
        Superbird/Modules/CommandPalette/CommandPalettePopover.h
        Superbird/Modules/CommandPalette/FuzzyMatcher.cpp
        Superbird/Modules/CommandPalette/FuzzyMatcher.h
        Superbird/Modules/CommandPalette/MathExpression.cpp
        Superbird/Modules/CommandPalette/MathExpression.h
        Superbird/Modules/CommandPalette/PaletteRanking.cpp
        Superbird/Modules/CommandPalette/PaletteRanking.h
    )
endif()

if (SUPERBIRD_MODULE_READER_VIEW)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_READER_VIEW=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/ReaderView/ArticleExtractor.cpp
        Superbird/Modules/ReaderView/ArticleExtractor.h
        Superbird/Modules/ReaderView/HtmlTree.cpp
        Superbird/Modules/ReaderView/HtmlTree.h
        Superbird/Modules/ReaderView/ReaderDocument.cpp
        Superbird/Modules/ReaderView/ReaderDocument.h
        Superbird/Modules/ReaderView/ReaderOverlay.cpp
        Superbird/Modules/ReaderView/ReaderOverlay.h
        Superbird/Modules/ReaderView/ReaderViewActions.cpp
        Superbird/Modules/ReaderView/ReaderViewActions.h
        Superbird/Modules/ReaderView/ReaderViewModule.cpp
        Superbird/Modules/ReaderView/ReaderViewModule.h
        Superbird/Modules/ReaderView/UrlResolver.cpp
        Superbird/Modules/ReaderView/UrlResolver.h
    )
endif()

if (SUPERBIRD_MODULE_WORKSPACES)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_WORKSPACES=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/Workspaces/WorkspaceModel.cpp
        Superbird/Modules/Workspaces/WorkspaceModel.h
        Superbird/Modules/Workspaces/WorkspaceGlyphs.cpp
        Superbird/Modules/Workspaces/WorkspaceGlyphs.h
        Superbird/Modules/Workspaces/WorkspacePicker.cpp
        Superbird/Modules/Workspaces/WorkspacePicker.h
        Superbird/Modules/Workspaces/WorkspacePresets.cpp
        Superbird/Modules/Workspaces/WorkspacePresets.h
        Superbird/Modules/Workspaces/WorkspaceStore.cpp
        Superbird/Modules/Workspaces/WorkspaceStore.h
        Superbird/Modules/Workspaces/WorkspaceSwitcher.cpp
        Superbird/Modules/Workspaces/WorkspaceSwitcher.h
        Superbird/Modules/Workspaces/WorkspaceSwitcherAccessible.cpp
        Superbird/Modules/Workspaces/WorkspaceSwitcherAccessible.h
        Superbird/Modules/Workspaces/WorkspacesActions.cpp
        Superbird/Modules/Workspaces/WorkspacesActions.h
        Superbird/Modules/Workspaces/WorkspacesModule.cpp
        Superbird/Modules/Workspaces/WorkspacesModule.h
    )
endif()

if (SUPERBIRD_MODULE_SPLIT_VIEW)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_SPLIT_VIEW=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/SplitView/SplitLayout.cpp
        Superbird/Modules/SplitView/SplitLayout.h
        Superbird/Modules/SplitView/SplitStore.cpp
        Superbird/Modules/SplitView/SplitStore.h
        Superbird/Modules/SplitView/SplitViewActions.cpp
        Superbird/Modules/SplitView/SplitViewActions.h
        Superbird/Modules/SplitView/SplitViewHost.cpp
        Superbird/Modules/SplitView/SplitViewHost.h
        Superbird/Modules/SplitView/SplitViewModule.cpp
        Superbird/Modules/SplitView/SplitViewModule.h
    )
endif()

if (SUPERBIRD_MODULE_GLANCE)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_GLANCE=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/Glance/GlanceActions.cpp
        Superbird/Modules/Glance/GlanceActions.h
        Superbird/Modules/Glance/GlanceModel.cpp
        Superbird/Modules/Glance/GlanceModel.h
        Superbird/Modules/Glance/GlanceModule.cpp
        Superbird/Modules/Glance/GlanceModule.h
        Superbird/Modules/Glance/GlanceOverlay.cpp
        Superbird/Modules/Glance/GlanceOverlay.h
    )
endif()

if (SUPERBIRD_MODULE_COMPACT_CHROME)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_COMPACT_CHROME=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/CompactChrome/CompactChromeActions.cpp
        Superbird/Modules/CompactChrome/CompactChromeActions.h
        Superbird/Modules/CompactChrome/CompactChromeModel.cpp
        Superbird/Modules/CompactChrome/CompactChromeModel.h
        Superbird/Modules/CompactChrome/CompactChromeModule.cpp
        Superbird/Modules/CompactChrome/CompactChromeModule.h
    )
endif()

if (SUPERBIRD_MODULE_INLINE_AUTOCOMPLETE)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_INLINE_AUTOCOMPLETE=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/InlineAutocomplete/InlineAutocompleteModule.cpp
        Superbird/Modules/InlineAutocomplete/InlineAutocompleteModule.h
    )
endif()

if (SUPERBIRD_MODULE_SWIPE_NAVIGATION)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_SWIPE_NAVIGATION=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/SwipeNavigation/SwipeNavigationModel.cpp
        Superbird/Modules/SwipeNavigation/SwipeNavigationModel.h
        Superbird/Modules/SwipeNavigation/SwipeNavigationModule.cpp
        Superbird/Modules/SwipeNavigation/SwipeNavigationModule.h
        Superbird/Modules/SwipeNavigation/SwipeNavigationPlatform.h
    )
    if (APPLE)
        target_sources(ladybird_impl PRIVATE Superbird/Modules/SwipeNavigation/SwipeNavigationPlatformMac.mm)
        set_source_files_properties(
            Superbird/Modules/SwipeNavigation/SwipeNavigationPlatformMac.mm
            PROPERTIES COMPILE_FLAGS "-fobjc-arc"
        )
    else()
        target_sources(ladybird_impl PRIVATE Superbird/Modules/SwipeNavigation/SwipeNavigationPlatform.cpp)
    endif()
endif()

# Wayland blur needs the Wayland client library and scanner. macOS has AppKit's vibrancy.
set(SUPERBIRD_HAS_WAYLAND_BLUR OFF)
if (LINUX AND NOT ANDROID AND WAYLAND_CLIENT_FOUND AND WAYLAND_SCANNER_FOUND)
    set(SUPERBIRD_HAS_WAYLAND_BLUR ON)
endif()
if (SUPERBIRD_MODULE_BACKGROUND_BLUR AND (APPLE OR SUPERBIRD_HAS_WAYLAND_BLUR))
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_BACKGROUND_BLUR=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/BackgroundBlur/BackgroundBlurModel.cpp
        Superbird/Modules/BackgroundBlur/BackgroundBlurModel.h
        Superbird/Modules/BackgroundBlur/BackgroundBlurModule.cpp
        Superbird/Modules/BackgroundBlur/BackgroundBlurModule.h
        Superbird/Modules/BackgroundBlur/BackgroundBlurPlatform.h
    )
endif()

if (SUPERBIRD_MODULE_BACKGROUND_BLUR AND APPLE)
    target_sources(ladybird_impl PRIVATE Superbird/Modules/BackgroundBlur/BackgroundBlurPlatformMac.mm)
    set_source_files_properties(
        Superbird/Modules/BackgroundBlur/BackgroundBlurPlatformMac.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc"
    )
endif()

if (SUPERBIRD_MODULE_BACKGROUND_BLUR AND SUPERBIRD_HAS_WAYLAND_BLUR)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/BackgroundBlur/WaylandBackgroundEffect.cpp
        Superbird/Modules/BackgroundBlur/WaylandBackgroundEffect.h
    )

    # ext-background-effect-v1.xml comes from wayland-protocols 1.50:
    # https://github.com/wayland-mirror/wayland-protocols/blob/1.50/staging/ext-background-effect/ext-background-effect-v1.xml
    pkg_get_variable(SUPERBIRD_WAYLAND_SCANNER wayland-scanner wayland_scanner)
    set(background_effect_xml "${CMAKE_CURRENT_SOURCE_DIR}/Superbird/Modules/BackgroundBlur/Protocols/ext-background-effect-v1.xml")
    set(background_effect_dir "${CMAKE_CURRENT_BINARY_DIR}/Superbird/Protocols")
    set(background_effect_header "${background_effect_dir}/ext-background-effect-v1-client-protocol.h")
    set(background_effect_code "${background_effect_dir}/ext-background-effect-v1-protocol.c")
    file(MAKE_DIRECTORY "${background_effect_dir}")
    add_custom_command(
        OUTPUT "${background_effect_header}"
        COMMAND "${SUPERBIRD_WAYLAND_SCANNER}" client-header "${background_effect_xml}" "${background_effect_header}"
        DEPENDS "${background_effect_xml}"
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${background_effect_code}"
        COMMAND "${SUPERBIRD_WAYLAND_SCANNER}" private-code "${background_effect_xml}" "${background_effect_code}"
        DEPENDS "${background_effect_xml}"
        VERBATIM
    )
    target_sources(ladybird_impl PRIVATE "${background_effect_header}" "${background_effect_code}")
    target_include_directories(ladybird_impl PRIVATE "${background_effect_dir}")
    target_link_libraries(ladybird_impl PRIVATE PkgConfig::WAYLAND_CLIENT)
endif()

if (SUPERBIRD_MODULE_CONTENT_BLOCKING)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_CONTENT_BLOCKING=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/ContentBlocking/ContentBlockingActions.cpp
        Superbird/Modules/ContentBlocking/ContentBlockingActions.h
        Superbird/Modules/ContentBlocking/ContentBlockingModule.cpp
        Superbird/Modules/ContentBlocking/ContentBlockingModule.h
    )
endif()

if (SUPERBIRD_MODULE_PASSWORDS)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_PASSWORDS=1)
    find_package(CURL REQUIRED)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/Passwords/Core/BitwardenCrypto.cpp
        Superbird/Modules/Passwords/Core/BitwardenCrypto.h
        Superbird/Modules/Passwords/Core/BitwardenProtocol.cpp
        Superbird/Modules/Passwords/Core/BitwardenProtocol.h
        Superbird/Modules/Passwords/Core/CsvTransfer.cpp
        Superbird/Modules/Passwords/Core/CsvTransfer.h
        Superbird/Modules/Passwords/Core/LocalVaultCrypto.cpp
        Superbird/Modules/Passwords/Core/LocalVaultCrypto.h
        Superbird/Modules/Passwords/Core/OnePasswordParser.cpp
        Superbird/Modules/Passwords/Core/OnePasswordParser.h
        Superbird/Modules/Passwords/Core/PasswordGenerator.cpp
        Superbird/Modules/Passwords/Core/PasswordGenerator.h
        Superbird/Modules/Passwords/Core/PasswordProvider.h
        Superbird/Modules/Passwords/Core/PasswordsActions.cpp
        Superbird/Modules/Passwords/Core/PasswordsActions.h
        Superbird/Modules/Passwords/Core/SavePrompt.cpp
        Superbird/Modules/Passwords/Core/SavePrompt.h
        Superbird/Modules/Passwords/Core/SharedCredentials.cpp
        Superbird/Modules/Passwords/Core/SharedCredentials.h
        Superbird/Modules/Passwords/Core/SharedCredentialsData.cpp
        Superbird/Modules/Passwords/Core/Totp.cpp
        Superbird/Modules/Passwords/Core/Totp.h
        Superbird/Modules/Passwords/Core/UriMatcher.cpp
        Superbird/Modules/Passwords/Core/UriMatcher.h
        Superbird/Modules/Passwords/Keyring/Keyring.h
        Superbird/Modules/Passwords/PasskeyBridge.cpp
        Superbird/Modules/Passwords/PasskeyBridge.h
        Superbird/Modules/Passwords/PasswordManagerService.cpp
        Superbird/Modules/Passwords/PasswordManagerService.h
        Superbird/Modules/Passwords/PasswordsModule.cpp
        Superbird/Modules/Passwords/PasswordsModule.h
        Superbird/Modules/Passwords/Providers/BitwardenProvider.cpp
        Superbird/Modules/Passwords/Providers/BitwardenProvider.h
        Superbird/Modules/Passwords/Providers/LocalVaultProvider.cpp
        Superbird/Modules/Passwords/Providers/LocalVaultProvider.h
        Superbird/Modules/Passwords/Providers/OnePasswordProvider.cpp
        Superbird/Modules/Passwords/Providers/OnePasswordProvider.h
        Superbird/Modules/Passwords/Storage/PasswordsStore.cpp
        Superbird/Modules/Passwords/Storage/PasswordsStore.h
        Superbird/Modules/Passwords/UI/InlineAutofillPopover.cpp
        Superbird/Modules/Passwords/UI/InlineAutofillPopover.h
        Superbird/Modules/Passwords/UI/PasswordPopover.cpp
        Superbird/Modules/Passwords/UI/PasswordPopover.h
        Superbird/Modules/Passwords/UI/PasswordsStyle.cpp
        Superbird/Modules/Passwords/UI/PasswordsStyle.h
        Superbird/Modules/Passwords/UI/ProviderSetupDialog.cpp
        Superbird/Modules/Passwords/UI/ProviderSetupDialog.h
        Superbird/Modules/Passwords/UI/SaveCredentialBar.cpp
        Superbird/Modules/Passwords/UI/SaveCredentialBar.h
    )
    target_link_libraries(ladybird_impl PRIVATE CURL::libcurl OpenSSL::Crypto)
    if (APPLE)
        target_sources(ladybird_impl PRIVATE Superbird/Modules/Passwords/Keyring/KeyringMacOS.mm)
        set_source_files_properties(
            Superbird/Modules/Passwords/Keyring/KeyringMacOS.mm
            PROPERTIES COMPILE_FLAGS "-fobjc-arc"
        )
        target_link_libraries(ladybird_impl PRIVATE "-framework Security" "-framework LocalAuthentication")
    elseif (LINUX AND NOT ANDROID)
        target_sources(ladybird_impl PRIVATE Superbird/Modules/Passwords/Keyring/KeyringLinux.cpp)
    endif()
endif()

if (SUPERBIRD_MODULE_NEW_TAB)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_NEW_TAB=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/NewTab/NewTabModel.cpp
        Superbird/Modules/NewTab/NewTabModel.h
        Superbird/Modules/NewTab/NewTabModule.cpp
        Superbird/Modules/NewTab/NewTabModule.h
        Superbird/Modules/NewTab/NewTabPage.cpp
        Superbird/Modules/NewTab/NewTabPage.h
        Superbird/Modules/NewTab/NewTabStore.cpp
        Superbird/Modules/NewTab/NewTabStore.h
    )
endif()

if (SUPERBIRD_MODULE_AI)
    # PUBLIC: main.cpp starts the superbird-mcp bridge when this is set.
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_AI=1)
    # NB: Answers render through LibWeb's Markdown converter, and the dev tools use its site customizations.
    target_link_libraries(ladybird_impl PRIVATE LibWeb)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/AI/AcpPane.cpp
        Superbird/Modules/AI/AcpPane.h
        Superbird/Modules/AI/AcpPaneWidgets.cpp
        Superbird/Modules/AI/AcpPaneWidgets.h
        Superbird/Modules/AI/AiModule.cpp
        Superbird/Modules/AI/AiModule.h
        Superbird/Modules/AI/AiDevTools.cpp
        Superbird/Modules/AI/AiSiteTools.cpp
        Superbird/Modules/AI/AiService.cpp
        Superbird/Modules/AI/AiService.h
        Superbird/Modules/AI/McpBridge.cpp
        Superbird/Modules/AI/McpBridge.h
        Superbird/Modules/AI/OrbWidget.cpp
        Superbird/Modules/AI/OrbWidget.h
        Superbird/Modules/AI/ProcessIdentity.cpp
        Superbird/Modules/AI/ProcessIdentity.h
        Superbird/Modules/AI/Core/AcpClient.cpp
        Superbird/Modules/AI/Core/AcpClient.h
        Superbird/Modules/AI/Core/AgentIsolation.cpp
        Superbird/Modules/AI/Core/AgentIsolation.h
        Superbird/Modules/AI/Core/AiFolder.cpp
        Superbird/Modules/AI/Core/AiFolder.h
        Superbird/Modules/AI/Core/AiApprovals.cpp
        Superbird/Modules/AI/Core/AiApprovals.h
        Superbird/Modules/AI/Core/AiPolicy.cpp
        Superbird/Modules/AI/Core/AiPolicy.h
        Superbird/Modules/AI/Core/BrowserTheme.cpp
        Superbird/Modules/AI/Core/BrowserTheme.h
        Superbird/Modules/AI/Core/ChatMarkdown.cpp
        Superbird/Modules/AI/Core/ChatMarkdown.h
        Superbird/Modules/AI/Core/DevLog.cpp
        Superbird/Modules/AI/Core/DevLog.h
        Superbird/Modules/AI/Core/Json.cpp
        Superbird/Modules/AI/Core/Json.h
        Superbird/Modules/AI/Core/McpSession.cpp
        Superbird/Modules/AI/Core/McpSession.h
        Superbird/Modules/AI/Core/PageInspect.cpp
        Superbird/Modules/AI/Core/PageInspect.h
        Superbird/Modules/AI/Core/PageAudit.cpp
        Superbird/Modules/AI/Core/PageAudit.h
        Superbird/Modules/AI/Core/PageSnapshot.cpp
        Superbird/Modules/AI/Core/SiteChats.cpp
        Superbird/Modules/AI/Core/SiteChats.h
        Superbird/Modules/AI/Core/SiteSuggestions.cpp
        Superbird/Modules/AI/Core/SiteSuggestions.h
        Superbird/Modules/AI/Core/Skills.cpp
        Superbird/Modules/AI/Core/Skills.h
        Superbird/Modules/AI/Core/ThemeOptions.cpp
        Superbird/Modules/AI/Core/ThemeOptions.h
        Superbird/Modules/AI/Core/PageSnapshot.h
        Superbird/Modules/AI/Core/Tools.cpp
        Superbird/Modules/AI/Core/Tools.h
        Superbird/Modules/AI/Core/Wire.cpp
        Superbird/Modules/AI/Core/Wire.h
    )
    # PageInspect reads the page's HTML with Reader View's tree, which the Reader View module owns when it is built.
    if (NOT SUPERBIRD_MODULE_READER_VIEW)
        target_sources(ladybird_impl PRIVATE
            Superbird/Modules/ReaderView/HtmlTree.cpp
            Superbird/Modules/ReaderView/HtmlTree.h
        )
    endif()
endif()

if (SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS)
    find_package(CURL REQUIRED)
    target_compile_definitions(ladybird_impl PUBLIC SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS=1)
    target_sources(ladybird_impl PRIVATE
        Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.cpp
        Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h
        Superbird/Modules/SiteCustomizations/SiteCustomizationsList.cpp
        Superbird/Modules/SiteCustomizations/SiteCustomizationsList.h
        Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.cpp
        Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h
        Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.cpp
        Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h
        Superbird/Modules/SiteCustomizations/SiteCustomizationsPage.cpp
        Superbird/Modules/SiteCustomizations/SiteCustomizationsPage.h
        Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.cpp
        Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h
    )
    target_link_libraries(ladybird_impl PRIVATE CURL::libcurl LibWeb)
endif()

if (SUPERBIRD_QA_PASSKEYS)
    message(WARNING "SUPERBIRD_QA_PASSKEYS is ON: this build can skip passkey user verification. Never ship it.")
    set_source_files_properties("${CMAKE_SOURCE_DIR}/Libraries/LibWebView/SuperbirdPasskeyStore.cpp"
        TARGET_DIRECTORY LibWebView
        PROPERTIES COMPILE_DEFINITIONS SUPERBIRD_QA_PASSKEYS=1)
endif()
