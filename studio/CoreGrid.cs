using System;
using System.Runtime.InteropServices;
using System.Windows;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static class CpuTopology
    {
        [DllImport("kernel32",SetLastError=true)]
        static extern bool GetLogicalProcessorInformationEx(int relationship,IntPtr data,ref int length);
        static readonly Lazy<int[]> counts=new Lazy<int[]>(Read);
        internal static int Count(bool logical){return counts.Value[logical?1:0];}
        static int[] Read()
        {
            int bytes=0,cores=0,threads=0;
            GetLogicalProcessorInformationEx(0,IntPtr.Zero,ref bytes);
            if(bytes>0){
                IntPtr data=Marshal.AllocHGlobal(bytes);
                try{
                    if(GetLogicalProcessorInformationEx(0,data,ref bytes)){
                        for(int off=0;off+32<=bytes;){
                            int size=Marshal.ReadInt32(data,off+4);
                            if(size<32 || size>bytes-off)break;
                            int groups=(ushort)Marshal.ReadInt16(data,off+30);
                            int count=0;
                            for(int g=0;g<groups;g++){
                                int mask=off+32+g*(IntPtr.Size+8);
                                if(mask+IntPtr.Size+8>off+size)break;
                                ulong bits=(ulong)Marshal.ReadIntPtr(data,mask).ToInt64();
                                while(bits!=0){count++;bits&=bits-1;}
                            }
                            if(count>0){cores++;threads+=count;}
                            off+=size;
                        }
                    }
                }finally{Marshal.FreeHGlobal(data);}
            }
            return new[]{cores,threads};
        }
    }

    internal struct CoreCells
    {
        internal int Columns,Rows;
        internal double Width,Height,Gap;
        internal bool LabelsFit(string label){return label=="none" || (Width>(label=="usage"?24:19) && Height>15);}
        // Mirrors the runtime's coreGridMetrics: Width and Height are the pitch, each cell is pitch-Gap,
        // so the last column and row end at the inner edge with the same inset as the first.
        internal static CoreCells Measure(double w,double h,double pad,int count,bool caption=true)
        {
            double innerW=w-2*pad,innerH=h-2*pad-(caption?25:0);
            if(count<=0 || innerW<5 || innerH<5)return new CoreCells();
            int cols=Math.Max(1,Math.Min(count,(int)Math.Ceiling(Math.Sqrt(count*innerW/innerH))));
            for(int factor=cols;factor>=Math.Max(1,cols/2);factor--)
                if(count%factor==0 && innerH/(count/factor)>=13){cols=factor;break;}
            int rows=(count+cols-1)/cols;
            double gap=Math.Min(4,Math.Min(innerW/cols,innerH/rows)*.15);
            return new CoreCells{Columns=cols,Rows=rows,Width=(innerW+gap)/cols,Height=(innerH+gap)/rows,Gap=gap};
        }
    }
    internal static partial class ContentResize
    {
        internal static CoreCells CoreCellsFor(Json item,Json theme,double scale,int count,int width,int height,string edge,bool melt)
        {
            bool bar=Format.IsBar(Format.S(item,"surface"));
            if(bar && Format.S(item,"barHeightMode")=="content")return new CoreCells();
            double w=DeviceSize(width,scale),h=DeviceSize(height,scale);
            double radius=SystemParameters.HighContrast?0:Format.N(theme,"radius",22);
            if(melt){
                double wings=2*EdgeShape.Shoulder(edge,"melt",w,h,radius,true);
                if(Format.Vertical(edge))h-=wings;else w-=wings;
                if(BarPreviewSizing.MeltRow.Applies("cores",w,h,false))return new CoreCells();
            }
            if(h<=46)return new CoreCells();
            return CoreCells.Measure(w,h,CardPadding(w,h,radius,CardBorder(theme,scale),!bar),count,Format.CardCaption(item));
        }
        internal static void SnapCoreGrid(Json widget,Json theme,double scale,int count,bool horizontal,bool vertical,
            ref int width,ref int height,int maxWidth,int maxHeight,string edge="floating",bool melt=false)
        {
            if(count<1)return;
            int rawW=width,rawH=height,bestDistance=Tolerance+1;
            double bestError=Double.PositiveInfinity;
            string labels=Format.S(widget,"coreLabels","index");
            for(int axis=0;axis<2;axis++){
                bool x=axis==1;
                if(x?!horizontal:!vertical)continue;
                int raw=x?rawW:rawH,limit=x?maxWidth:maxHeight;
                CoreCells previous=new CoreCells();
                for(int v=Math.Max(16,raw-Tolerance-1);v<=Math.Min(limit,raw+Tolerance+1);v++){
                    var now=CoreCellsFor(widget,theme,scale,count,x?v:rawW,x?rawH:v,edge,melt);
                    double error=now.Width-now.Height,prior=previous.Width-previous.Height;
                    if(now.Columns>0 && now.LabelsFit(labels) && (Math.Abs(error)<.0001 ||
                        (previous.Columns==now.Columns && previous.LabelsFit(labels) && prior*error<=0))){
                        int stop=v;
                        if(Math.Abs(prior)<Math.Abs(error) && previous.Columns==now.Columns){stop--;error=prior;}
                        int distance=Math.Abs(raw-stop);
                        if(distance<=Tolerance && (distance<bestDistance || distance==bestDistance && Math.Abs(error)<bestError)){
                            bestDistance=distance;bestError=Math.Abs(error);
                            width=x?stop:rawW;height=x?rawH:stop;
                        }
                    }
                    previous=now;
                }
            }
        }
    }
}
