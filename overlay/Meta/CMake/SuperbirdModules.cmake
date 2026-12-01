include_guard()

# Build-time toggles for Superbird's pick-and-choose modules.
# Disable any module at configure time (e.g. -DSUPERBIRD_MODULE_TREE_TABS=OFF)
# to omit it from the build completely. UI/Qt/Superbird/CMakeLists.txt turns each
# enabled option into a SUPERBIRD_MODULE_<NAME> compile definition on ladybird_impl.
option(SUPERBIRD_MODULE_TREE_TABS "Build the Superbird Tree-Style Tabs module" ON)
option(SUPERBIRD_MODULE_COMMAND_PALETTE "Build the Superbird Command Palette module" ON)
option(SUPERBIRD_MODULE_READER_VIEW "Build the Superbird Reader View module" ON)
option(SUPERBIRD_MODULE_WORKSPACES "Build the Superbird Workspaces module" ON)
option(SUPERBIRD_MODULE_SPLIT_VIEW "Build the Superbird Split View module" ON)
option(SUPERBIRD_MODULE_GLANCE "Build the Superbird Glance module" ON)
option(SUPERBIRD_MODULE_COMPACT_CHROME "Build the Superbird Compact Chrome (auto-hide toolbar) module" ON)
option(SUPERBIRD_MODULE_INLINE_AUTOCOMPLETE "Build the Superbird Inline Autocomplete (address bar completion switch) module" ON)
option(SUPERBIRD_MODULE_SWIPE_NAVIGATION "Build the Superbird Swipe Navigation (touchpad back/forward) module" ON)
option(SUPERBIRD_MODULE_BACKGROUND_BLUR "Build the Superbird Background Blur (see-through chrome on Wayland) module" ON)
option(SUPERBIRD_MODULE_CONTENT_BLOCKING "Build the Superbird uBO-compatible Content Blocking module" ON)
option(SUPERBIRD_MODULE_PASSWORDS "Build the Superbird Multi-Provider Password Manager module" ON)
option(SUPERBIRD_MODULE_NEW_TAB "Build the Superbird New Tab page module" ON)
option(SUPERBIRD_MODULE_AI "Build the Superbird AI module (a connection apps such as Claude Desktop use to drive tabs)" ON)
option(SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS "Build the Superbird Themes and Scripts module" ON)

# Test builds only, never for a release: a passkey authenticator that keeps its passkeys in memory and confirms the
# user without asking, so passkey tests can run in a VM. It is used only when SUPERBIRD_QA_PASSKEYS=1 is also set in
# the environment of the browser.
option(SUPERBIRD_QA_PASSKEYS "Test builds only: passkeys that need no user verification (with SUPERBIRD_QA_PASSKEYS=1)" OFF)
