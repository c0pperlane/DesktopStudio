// Without a target framework the runtime treats Studio as a .NET Framework 4.0 app: WPF per-monitor
// DPI scaling and the .NET 4.7.1-4.8 accessibility improvements (keyboard tooltips, live regions,
// focus visuals in high contrast) stay switched off.
[assembly: System.Runtime.Versioning.TargetFramework(".NETFramework,Version=v4.8", FrameworkDisplayName=".NET Framework 4.8")]
