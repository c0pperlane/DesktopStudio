using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;

namespace DesktopStudio.Packaging
{
    // Use the inbox Appx Packaging API so creating the optional package doesn't add an SDK dependency.
    public static class IdentityPackage
    {
        [StructLayout(LayoutKind.Sequential)]
        struct PackageSettings { public int ForceZip32; public IntPtr HashMethod; }

        [ComImport, Guid("BEB94909-E451-438B-B5A7-D79E767B75D8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IAppxFactory
        {
            IAppxPackageWriter CreatePackageWriter(IStream output, ref PackageSettings settings);
        }

        [ComImport, Guid("9099E33B-246F-41E4-881A-008EB613F858"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        interface IAppxPackageWriter
        {
            void AddPayloadFile([MarshalAs(UnmanagedType.LPWStr)] string name,
                [MarshalAs(UnmanagedType.LPWStr)] string contentType, int compression, IStream input);
            void Close(IStream manifest);
        }

        [DllImport("urlmon.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
        static extern void CreateUri(string uri, uint flags, UIntPtr reserved, out IntPtr result);

        [DllImport("shlwapi.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
        static extern void SHCreateStreamOnFileEx(string path, uint mode, uint attributes,
            [MarshalAs(UnmanagedType.Bool)] bool create, IStream template, out IStream stream);

        static IStream Open(string path, bool write)
        {
            IStream stream;
            SHCreateStreamOnFileEx(path, write ? 0x1012u : 0x20u, 0x80, write, null, out stream);
            return stream;
        }

        public static void Build(string directory, string destination)
        {
            var factory = (IAppxFactory)Activator.CreateInstance(Type.GetTypeFromCLSID(
                new Guid("5842A140-FF9F-4166-8F5C-62F5B7B0C781"), true));
            var settings = new PackageSettings();
            IStream output = null, manifest = null;
            IAppxPackageWriter writer = null;
            try
            {
                CreateUri("http://www.w3.org/2001/04/xmlenc#sha256", 0, UIntPtr.Zero, out settings.HashMethod);
                output = Open(destination, true);
                writer = factory.CreatePackageWriter(output, ref settings);
                foreach (string logo in new[] { "Square44.png", "Square150.png", "StoreLogo.png" })
                {
                    IStream content = Open(Path.Combine(directory, "Assets", logo), false);
                    try { writer.AddPayloadFile("PanelIdentity\\Assets\\" + logo, "image/png", 1, content); }
                    finally { Marshal.ReleaseComObject(content); }
                }
                manifest = Open(Path.Combine(directory, "AppxManifest.xml"), false);
                writer.Close(manifest);
            }
            finally
            {
                if (manifest != null) Marshal.ReleaseComObject(manifest);
                if (writer != null) Marshal.ReleaseComObject(writer);
                if (output != null) Marshal.ReleaseComObject(output);
                if (settings.HashMethod != IntPtr.Zero) Marshal.Release(settings.HashMethod);
                Marshal.ReleaseComObject(factory);
            }
        }
    }
}
