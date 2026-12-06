# Windows notification access

The Studio notification panel can display real Windows notifications after you register this copy and grant **Desktop Studio Panels** access in the Windows consent prompt. Registration applies to the current Windows user. The panel can also open the Windows notification center.

## Register a copy

Keep `PanelIdentity` next to `Panels.exe` in the folder you plan to use. Close open Studio panels. In the notification panel, choose the registration action, or run this command from the folder containing `Panels.exe` in Windows PowerShell.

```powershell
& .\PanelIdentity\Register.ps1
```

This helper uses the adjacent publisher-signed `DesktopStudio.Panels.msix` when present. Source builds include a loose manifest and a package prepared for signing. Registering the loose manifest requires Windows to permit development apps, normally through Developer Mode. Windows reports policy and signing failures through the helper. The helper uses your existing Windows policy and certificate trust settings.

Reopen the notification panel and choose its access action. Windows asks for consent separately. Windows Settings → Privacy & security → Notifications controls this permission. Run the following read-only command to check the install layout.

```powershell
& .\PanelIdentity\Register.ps1 -Check
```

## Remove or move

The Studio installer checks for this copy’s registration when you uninstall. For a portable copy, close Studio panels and run the following command before moving or deleting the folder. Register again from the new location after moving. Only one copy for the same package identity can be registered per user.

```powershell
& .\PanelIdentity\Register.ps1 -Remove
```

## Sign a release

The build uses Windows’ Appx Packaging API to generate `DesktopStudio.Panels.unsigned.msix` with the Studio logo assets. From a Windows SDK developer command prompt, copy that file to `DesktopStudio.Panels.msix` in this folder, then sign the copy with your trusted code-signing certificate. The certificate subject must match `CN=Desktop Studio`. If the release publisher changes, update the publisher in **both** source manifests and the registration helper, then rebuild Panels and the package before signing. Distribute the signed file alongside `Register.ps1`. The package manager verifies it during registration.

```powershell
Copy-Item .\DesktopStudio.Panels.unsigned.msix .\DesktopStudio.Panels.msix
signtool sign /fd SHA256 /sha1 YOUR_CERTIFICATE_THUMBPRINT .\DesktopStudio.Panels.msix
signtool verify /pa .\DesktopStudio.Panels.msix
```

The process manifest associates only `Panels.exe` with the identity. The notification panel requests permission through `UserNotificationListener` when you choose to connect it. [Microsoft’s external-location packaging guide](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/grant-identity-to-nonpackaged-apps) · [Windows notification listener](https://learn.microsoft.com/en-us/windows/uwp/design/shell/tiles-and-notifications/notification-listener)
