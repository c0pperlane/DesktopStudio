using System;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Collections.Generic;
using System.Threading.Tasks;

namespace DesktopStudio
{
    internal static class TaskPreviewIcons
    {
        // Layout previews use representative windows. Launcher targets are loaded separately.
        static readonly string[] paths={
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows),"explorer.exe"),
            Path.Combine(Environment.SystemDirectory,"notepad.exe"),
            Assembly.GetExecutingAssembly().Location
        };
        static readonly ImageSource[] cache=new ImageSource[paths.Length];
        static readonly Dictionary<string,Task<ImageSource>> launchers=new Dictionary<string,Task<ImageSource>>(StringComparer.OrdinalIgnoreCase);

        internal static bool LocalExecutable(string path)
        {
            return path!=null && path.Length>6 && Char.IsLetter(path[0]) && path[1]==':' && (path[2]=='\\'||path[2]=='/') &&
                path.EndsWith(".exe",StringComparison.OrdinalIgnoreCase);
        }
        internal static Task<ImageSource> Launcher(string path)
        {
            if(!LocalExecutable(path))return null;
            Task<ImageSource> result;
            if(launchers.TryGetValue(path,out result))return result;
            if(launchers.Count>=64){
                string evict=null;
                foreach(var entry in launchers)if(entry.Value.IsCompleted){evict=entry.Key;break;}
                if(evict==null)return null;
                launchers.Remove(evict);
            }
            result=Task.Run<ImageSource>(delegate{
                try{
                    var drive=new DriveInfo(path.Substring(0,1));
                    if(drive.DriveType!=DriveType.Fixed && drive.DriveType!=DriveType.Removable)return null;
                    return Extract(path);
                }catch(ArgumentException){return null;}catch(IOException){return null;}catch(UnauthorizedAccessException){return null;}
            });
            launchers[path]=result;return result;
        }

        static ImageSource Extract(string path)
        {
            try{
                if(File.Exists(path))using(var icon=System.Drawing.Icon.ExtractAssociatedIcon(path)){
                    if(icon!=null){
                        var image=Imaging.CreateBitmapSourceFromHIcon(icon.Handle,Int32Rect.Empty,BitmapSizeOptions.FromEmptyOptions());
                        image.Freeze();return image;
                    }
                }
            }catch(ArgumentException){}catch(ExternalException){}catch(IOException){}catch(UnauthorizedAccessException){}
            return null;
        }

        internal static ImageSource Get(int index)
        {
            if(cache[index]!=null)return cache[index];
            return cache[index]=Extract(paths[index])??Fallback(index);
        }
        static ImageSource Fallback(int index)
        {
            var drawing=new DrawingGroup();
            using(var g=drawing.Open()){
                g.DrawRectangle(Brushes.Transparent,null,new Rect(0,0,24,24));
                if(index==0){
                    g.DrawRoundedRectangle(Brushes.Peru,null,new Rect(1,4,9,7),2,2);
                    g.DrawRoundedRectangle(Brushes.Goldenrod,null,new Rect(1,7,22,14),2,2);
                    g.DrawRoundedRectangle(Brushes.Wheat,null,new Rect(2,10,20,9),2,2);
                }else if(index==1){
                    g.DrawRoundedRectangle(Brushes.SteelBlue,null,new Rect(4,2,16,20),2,2);
                    g.DrawRectangle(Brushes.AliceBlue,null,new Rect(6,5,12,14));
                    for(int y=8;y<=14;y+=3)g.DrawRectangle(Brushes.SlateGray,null,new Rect(8,y,8,1));
                }else{
                    g.DrawRoundedRectangle(Brushes.WhiteSmoke,null,new Rect(1,1,22,22),6,6);
                    g.DrawRoundedRectangle(Brushes.DimGray,null,new Rect(6,6,12,4),1,1);
                    g.DrawRectangle(Brushes.DimGray,null,new Rect(6,12,4,6));
                    g.DrawRectangle(Brushes.DimGray,null,new Rect(12,12,6,6));
                }
            }
            var image=new DrawingImage(drawing);image.Freeze();return image;
        }
    }
}
