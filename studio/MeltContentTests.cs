using System;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace DesktopStudio
{
    internal sealed partial class Editor
    {
        static void TestMeltContent()
        {
            var app=Format.Widget("activeWindow","top","left",64,40);
            app["appIconMode"]="symbol";app["appIconSize"]=32;app["barHeightMode"]="content";
            var theme=Format.Skin("Midnight");theme["iconColor"]="#00FF00";theme["text"]="#FF0040";
            var size=BarPreviewSizing.Measure(app,theme,"top","melt",new Size(1000,600));
            if(size!=new Size(64,40))throw new Exception("A narrow Melt app should fit its configured icon in one 40-DIP row, got "+size);
            var side=BarPreviewSizing.Measure(app,theme,"left","melt",new Size(1000,600));
            if(side!=new Size(64,54))throw new Exception("A side Melt app lost its icon lane, got "+side);
            app["appIconMode"]="hidden";
            var hidden=new BarPreviewSizing.MeltRow(app,40,36,true);
            if(hidden.Icon!=0 || hidden.LabelWidth<30 || hidden.IconOnly)
                throw new Exception("Hidden app icons must keep their title lane in a narrow Melt tab.");
            app["appIconMode"]="symbol";
            var launcherRow=new BarPreviewSizing.MeltRow(app,120,40,false);
            if(launcherRow.Icon!=32 || launcherRow.LabelLeft!=46 || launcherRow.LabelWidth!=66)
                throw new Exception("The full-size icon or six-DIP title gap changed in a wide Melt app.");
            var note=Format.Widget("notifications","dock","right",80,32);
            note["barHeightMode"]="content";
            var noteSize=BarPreviewSizing.Measure(note,theme,"bottom","melt",new Size(1000,600));
            if(noteSize.Height!=40 || !new BarPreviewSizing.MeltRow(note,60,40,true).IconOnly)
                throw new Exception("A wrapping Melt caption oscillated across the compact icon threshold, measured "+noteSize+
                    " with radius "+Format.N(theme,"radius",22)+".");
            var readout=new BarPreviewSizing.MeltRow(Format.Widget("memory","top","right",48,36),42,36,false);
            if(readout.Icon!=0 || readout.LabelWidth<30 || readout.IconOnly)
                throw new Exception("A narrow Melt readout lost its value.");
            var tasks=Format.Widget("tasks","dock","center",44,120);tasks["taskButtonStyle"]="icon";
            var grid=new BarPreviewSizing.TaskGrid(3,44,100,false,tasks,true);
            if(grid.Rows!=3 || Math.Abs(grid.CellHeight-100.0/3)>.001)
                throw new Exception("A fixed Melt sidebar should stack all three running apps.");
            var layout=Format.Preset(Format.Presets[0]);layout["topBarEdgeStyle"]="melt";
            var start=Format.Widget("startMenu","top","left",44,40);
            if(!Format.SupportsTheme(layout,start,"iconColor") || Format.SupportsTheme(layout,start,"font"))
                throw new Exception("A compact Melt Start button exposed the wrong appearance controls.");
            var documents=Format.Widget("launcher","top","left",100,36);
            documents["label"]="Documents";documents["barWidthMode"]="content";documents["appIconSize"]=32;
            var face=new Typeface(new FontFamily(Format.S(theme,"font")+", Segoe UI"),FontStyles.Normal,FontWeights.Normal,FontStretches.Normal);
            var title=new FormattedText("Documents",System.Globalization.CultureInfo.CurrentCulture,FlowDirection.LeftToRight,face,14,Brushes.White,1);
            foreach(double scale in new[]{1,1.25,1.5,2}){
                var fit=BarPreviewSizing.Measure(documents,theme,"top","melt",new Size(1000,600),0,scale);
                double body=fit.Width-2*EdgeShape.Shoulder("top","melt",fit.Width,fit.Height,22,true);
                var row=new BarPreviewSizing.MeltRow(documents,body,fit.Height,false);
                var icon=row.IconBounds("top",body,fit.Height,22,scale,scale,0,0);
                if(icon.Width!=32 || icon.Left<=row.Inset || body-icon.Right-BarPreviewSizing.SnapMelt(6,0,scale)
                    -BarPreviewSizing.SnapMelt(row.Inset,0,scale)+.01<title.WidthIncludingTrailingWhitespace)
                    throw new Exception("The Melt corner took space from the fitted Documents title at "+scale+"×.");
            }
            documents["barHeightMode"]="content";
            foreach(double scale in new[]{1,1.25,1.5,2}){
                var fit=BarPreviewSizing.Measure(documents,theme,"right","melt",new Size(1000,600),0,scale);
                double body=fit.Height-2*EdgeShape.Shoulder("right","melt",fit.Width,fit.Height,22,true);
                var row=new BarPreviewSizing.MeltRow(documents,fit.Width,body,true);
                var icon=row.IconBounds("right",fit.Width,body,22,scale,scale,0,0);
                if(icon.Width!=32 || BarPreviewSizing.SnapMelt(fit.Width,0,scale)-icon.Right-BarPreviewSizing.SnapMelt(6,0,scale)
                    -BarPreviewSizing.SnapMelt(row.Inset,0,scale)+.01<title.WidthIncludingTrailingWhitespace)
                    throw new Exception("Right Melt layout "+fit+" with icon "+icon+" and title "+title.WidthIncludingTrailingWhitespace+" at "+scale+"×.");
            }
            if(SystemParameters.HighContrast)return;
            foreach(string edge in new[]{"top","bottom","left","right"})foreach(double dpi in new[]{1,1.25,1.5,2}){
                bool vertical=Format.Vertical(edge);
                int w=vertical?44:72,h=vertical?72:44;
                var art=new WidgetArt(app,theme,true,w,h,new DateTime(2025,1,1));
                VisualTreeHelper.SetRootDpi(art,new DpiScale(dpi,dpi));art.SetAttachment(edge,"melt");
                art.Measure(new Size(w,h));art.Arrange(new Rect(0,0,w,h));art.UpdateLayout();
                int width=(int)(w*dpi),height=(int)(h*dpi);
                var image=new RenderTargetBitmap(width,height,96*dpi,96*dpi,PixelFormats.Pbgra32);image.Render(art);
                var rgba=new byte[width*height*4];image.CopyPixels(rgba,width*4,0);
                int left=width,right=-1,top=height,bottom=-1;
                for(int y=0;y<height;y++)for(int x=0;x<width;x++){
                    int i=4*(width*y+x);
                    if(rgba[i+2]>180 && rgba[i+1]<50)throw new Exception("A narrow Melt app drew a clipped title.");
                    if(rgba[i+1]>150 && rgba[i+2]<100){
                        left=Math.Min(left,x);right=Math.Max(right,x);top=Math.Min(top,y);bottom=Math.Max(bottom,y);
                    }
                }
                if((right-left+1)/dpi<27 || (bottom-top+1)/dpi<21 || Math.Abs((left+right+1)/2.0-width/2.0)>2*dpi ||
                    Math.Abs((top+bottom+1)/2.0-height/2.0)>2*dpi)
                    throw new Exception("Melt app icon bounds "+left+","+top+" to "+right+","+bottom+" in "+width+"×"+height+" on "+edge+" at "+dpi+"×.");
            }
        }
    }
}
