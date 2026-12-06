using System;
using System.Windows;
using Json=System.Collections.Generic.Dictionary<string,object>;

namespace DesktopStudio
{
    internal static partial class ContentResize
    {
        internal const int Tolerance=6;

        internal static double DeviceSize(double dips,double scale)
        {
            return Math.Round(dips*scale,MidpointRounding.AwayFromZero)/scale;
        }

        internal static double CardPadding(double width,double height,double radius,double border,bool floating)
        {
            double pad=Math.Min(Math.Min(21,Math.Max(9,width*.06)),Math.Min(width*.13,height*.17));
            double inner=Math.Min(radius,Math.Min(width,height)*.5)-border;
            return !floating||inner<=0?pad:Math.Max(pad,border+inner*(1-1/Math.Sqrt(2)));
        }

        internal static double CardBorder(Json theme,double scale)
        {
            bool outline=SystemParameters.HighContrast||Format.S(theme,"finish")=="outline";
            return Math.Max(1,Math.Round((outline?2:1.5)*scale,MidpointRounding.AwayFromZero))/scale;
        }

        internal static int GpuRows(double height,double pad,bool memory,int adapters)
        {
            int stride=memory?38:22;
            return Math.Max(0,Math.Min(adapters,(int)Math.Floor((height-2*pad-23+5+.0001)/stride)));
        }

        // -1 means the CPU/memory summary has not reached its full height.
        internal static int SystemRows(double width,double height,double pad,int adapters)
        {
            double remaining=height-2*pad-78;
            if(width<158 || height<91 || remaining<-.0001)return -1;
            return Math.Max(0,Math.Min(adapters+2,(int)Math.Floor((remaining-4+.0001)/17)));
        }

        internal struct SystemCoreStrip
        {
            internal int Columns,Rows;
            internal double Heading,Top,Cell,Bottom;
            internal const double Gap=3;
            internal bool Fits(double height,double pad){return Columns>0 && Bottom+pad<=height+.0001;}
        }
        internal static int SystemCoreCount(Json item)
        {
            string mode=Format.S(item,"systemCores","off");
            return mode=="off"?0:CpuTopology.Count(mode=="logical");
        }
        internal static SystemCoreStrip SystemCells(double width,double pad,int adapters,int count)
        {
            var grid=new SystemCoreStrip();
            if(width<158 || count<1)return grid;
            double available=width-2*pad;
            grid.Columns=Math.Max(1,Math.Min(count,(int)((available+SystemCoreStrip.Gap)/17)));
            grid.Rows=(count+grid.Columns-1)/grid.Columns;
            grid.Cell=Math.Min(18,(available-(grid.Columns-1)*SystemCoreStrip.Gap)/grid.Columns);
            grid.Heading=pad+23+55+5+(adapters+2)*17+5;
            grid.Top=grid.Heading+18;
            grid.Bottom=grid.Top+grid.Rows*(grid.Cell+SystemCoreStrip.Gap)-SystemCoreStrip.Gap;
            return grid;
        }
        internal static bool HasReadoutStops(Json item)
        {
            string type=Format.S(item,"type");
            return type=="gpu"||type=="system"||type=="cpu"||type=="lyrics"||type=="nowPlaying"||type=="clock"
                ||(type=="network"&&Format.S(item,"networkValue")=="both")
                ||(type=="activeWindow"&&Format.S(item,"activeText")=="both");
        }

        internal static int ReadoutHeight(Json item,Json theme,int width,int height,double displayScale,int adapters,
            int limit=4320,string edge="floating",bool melt=false)
        {
            bool bar=Format.IsBar(Format.S(item,"surface"));
            if(!HasReadoutStops(item)||(bar&&Format.S(item,"barHeightMode")=="content"))return height;
            string type=Format.S(item,"type");
            bool memory=Format.B(item,"gpuShowMemory",true);
            string chart=Format.S(item,"cpuChart","history"),clock=Format.S(item,"style",Format.S(item,"clockFace","digital"));
            double outerWidth=DeviceSize(width,displayScale);
            double border=CardBorder(theme,displayScale);
            double radius=SystemParameters.HighContrast?0:Format.N(theme,"radius",22);
            Func<int,int> stage=dips=>{
                double w=outerWidth,h=DeviceSize(dips,displayScale);
                if(melt){
                    double trim=2*EdgeShape.Shoulder(edge,"melt",w,h,radius,true);
                    if(Format.Vertical(edge))h-=trim;else w-=trim;
                    if(BarPreviewSizing.MeltRow.Applies(type,w,h,false))return 0;
                }
                if(h<=46)return 0;
                double pad=CardPadding(w,h,radius,border,!bar);
                switch(type){
                    case "gpu":return GpuRows(h,pad,memory,adapters);
                    case "system":return 1+SystemRows(w,h,pad,adapters)+
                        (SystemCells(w,pad,adapters,SystemCoreCount(item)).Fits(h,pad)?1:0);
                    case "cpu":return (h>=84?1:0)+(h>=86&&chart!="none"?1:0)+(h>100&&chart=="history"?1:0);
                    case "lyrics":return h>=118?1:0;
                    case "nowPlaying":
                        if(w<188||h<80)return 0;
                        if(!Format.B(item,"mediaArtwork",true))return 1;
                        double side=Math.Min(76,w*.29),room=h-2*pad-24;
                        return (side>=29&&room+.0001>=29?1:0)+(side>=29&&room+.0001>=side?1:0);
                    case "clock":
                        if(clock=="analog"||clock=="minimal")return 0;
                        return (w>=260&&h>=94?1:0)+((bar||Format.B(item,"clockShowDate",true))&&h>=100?1:0);
                    default:return h>=84?1:0;
                }
            };
            // Search only inside the magnet's range. A stop is the first profile DIP
            // that yields another complete row after conversion to the monitor's pixels.
            int start=Math.Max(16,height-Tolerance),end=Math.Min(limit,height+Tolerance);
            int previous=stage(start-1),best=height,distance=Tolerance+1;
            for(int h=start;h<=end;h++){
                int current=stage(h),delta=Math.Abs(h-height);
                if((current>previous||h==36)&&delta<distance){best=h;distance=delta;}
                previous=current;
            }
            return best;
        }
    }
}
