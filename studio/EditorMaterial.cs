using System.Windows;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        readonly SurfaceMaterial editorMaterial;
        int editorOpacity=-1;
        bool editorContrast;
        void ApplyEditorMaterial()
        {
            var theme=Format.Theme(layout);
            int percent=SurfaceMaterial.Opacity(theme);
            if(editorOpacity!=percent || editorContrast!=SystemParameters.HighContrast){
                editorOpacity=percent;editorContrast=SystemParameters.HighContrast;
                window.Background=SurfaceMaterial.Tint(Palette.Get("#111111"),percent);
                window.Resources["EditorLibraryFill"]=SurfaceMaterial.Tint(Palette.Get("#1A1A1A"),percent);
                window.Resources["EditorWellFill"]=SurfaceMaterial.Tint(Palette.Get("#171717"),percent);
                window.Resources["EditorDetailFill"]=SurfaceMaterial.Tint(Palette.Get("#202020"),percent);
                window.Resources["EditorPlacedFill"]=SurfaceMaterial.Tint(Palette.Get("#1B1B1B"),percent);
                window.Resources["EditorInspectorFill"]=SurfaceMaterial.Tint(Palette.Get("#1C1C1C"),percent);
            }
            editorMaterial.Configure(theme);
        }
    }
}
