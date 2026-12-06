# Quickshell.Services.Pam on Windows: PamContext / PamResult / PamError (pam.*) with the
# Windows backend in pamauth.* (LogonUserW password check, Windows Hello via
# UserConsentVerifier, pam_faillock-like rate limit). See pam.hpp.
qmlhost_qml_module(qmlhost-mod-pam
	URI Quickshell.Services.Pam
	SOURCES pam.hpp pam.cpp pamauth.hpp pamauth.cpp
	DEPENDS qmlhost-mod-support Qt::Gui
)
target_compile_definitions(qmlhost-mod-pam PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(qmlhost-mod-pam PRIVATE advapi32 netapi32 secur32 user32 runtimeobject windowsapp)
