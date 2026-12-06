using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;
using DesktopStudio.Chrome;

namespace DesktopStudio.Shell
{
    sealed class SurfaceSwatch : Button
    {
        public string Hex {get;private set;}
        public SurfaceSwatch(string name,string hex)
        {
            AccessibleName=name;Height=30;FlatStyle=FlatStyle.Flat;FlatAppearance.BorderSize=0;
            SetStyle(ControlStyles.UserPaint|ControlStyles.OptimizedDoubleBuffer|ControlStyles.ResizeRedraw,true);SetColor(hex);
        }
        public void SetColor(string hex){Hex=hex;Text=hex;AccessibleDescription=hex;Invalidate();}
        protected override void OnPaint(PaintEventArgs e)
        {
            var g=e.Graphics;float d=g.DpiX/96f;g.Clear(Parent.BackColor);
            Surface.PaintShape(g,new RectangleF(.5f,.5f,Width-1,Height-1),9*d,Surface.Raised,Focused?Surface.Accent:Surface.Border);
            float edge=Math.Min(15*d,Height-4*d),off=(Height-edge)/2;
            Surface.PaintShape(g,new RectangleF(10*d,off,edge,edge),4*d,ColorTranslator.FromHtml(Hex),Surface.Muted);
            TextRenderer.DrawText(g,Hex,Font,new Rectangle((int)(32*d),0,Width-(int)(34*d),Height),Surface.Text,
                TextFormatFlags.VerticalCenter|TextFormatFlags.Left|TextFormatFlags.SingleLine|TextFormatFlags.NoPadding);
        }
        protected override void OnGotFocus(EventArgs e){base.OnGotFocus(e);Invalidate();}
        protected override void OnLostFocus(EventArgs e){base.OnLostFocus(e);Invalidate();}
    }

    sealed class SurfacePreview : Control
    {
        SurfaceStyle style;
        readonly Font body=new Font("Segoe UI",11,FontStyle.Regular,GraphicsUnit.Pixel);
        readonly Font heading=new Font("Segoe UI Semibold",15,FontStyle.Regular,GraphicsUnit.Pixel);
        readonly Font icons=new Font("Segoe MDL2 Assets",18,FontStyle.Regular,GraphicsUnit.Pixel);
        readonly Font small=new Font("Segoe UI",9.5f,FontStyle.Regular,GraphicsUnit.Pixel);
        internal SurfacePreview()
        {
            BackColor=Surface.Base;SetStyle(ControlStyles.UserPaint|ControlStyles.AllPaintingInWmPaint|ControlStyles.OptimizedDoubleBuffer|ControlStyles.ResizeRedraw,true);
            AccessibleName="Surface preview";
        }
        internal void UpdateStyle(SurfaceStyle current)
        {
            style=current;AccessibleDescription=current.Preset+" preview for "+current.Surface;Invalidate();
        }
        protected override void Dispose(bool disposing)
        {
            if(disposing){body.Dispose();heading.Dispose();icons.Dispose();small.Dispose();}
            base.Dispose(disposing);
        }
        static Color Blend(Color a,Color b,float weight)
        {
            return Color.FromArgb((int)(a.R+(b.R-a.R)*weight),(int)(a.G+(b.G-a.G)*weight),(int)(a.B+(b.B-a.B)*weight));
        }
        static void TextAt(Graphics g,string text,Font font,Color color,float x,float y,float width,float height,bool center=false)
        {
            using(var brush=new SolidBrush(color))
            using(var fmt=new StringFormat{Alignment=center?StringAlignment.Center:StringAlignment.Near,LineAlignment=StringAlignment.Center,
                FormatFlags=StringFormatFlags.NoWrap,Trimming=StringTrimming.EllipsisCharacter})
                g.DrawString(text,font,brush,new RectangleF(x,y,width,height),fmt);
        }
        protected override void OnPaint(PaintEventArgs e)
        {
            var g=e.Graphics;g.Clear(BackColor);if(style==null || Width<5 || Height<5)return;
            g.SmoothingMode=SmoothingMode.AntiAlias;g.TextRenderingHint=System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
            using(var path=Surface.Shape(new RectangleF(1,1,Width-2,Height-2),16*g.DpiX/96f))
            using(var backdrop=new LinearGradientBrush(ClientRectangle,Color.FromArgb(53,55,57),Color.FromArgb(24,25,27),125f))
            using(var border=new Pen(Surface.Border)){
                g.FillPath(backdrop,path);g.DrawPath(border,path);
            }
            const float w=252;float h=style.Surface=="start"?233:style.Surface=="notifications"?222:style.Surface=="quick-settings"?(style.HideMedia?145:182):132;
            float inset=Math.Min(17,Math.Min(Width,Height)*.045f);
            float zoom=Math.Min((Width-inset*2)/w,(Height-inset*2)/h);
            zoom=Math.Min(zoom,1.3f*g.DpiX/96f);if(zoom<=0)return;
            var initial=g.Save();g.TranslateTransform((Width-w*zoom)/2,(Height-h*zoom)/2);g.ScaleTransform(zoom,zoom);
            Color surface=ColorTranslator.FromHtml(style.Background),line=ColorTranslator.FromHtml(style.Border);
            Color ink=ColorTranslator.FromHtml(style.Foreground),accent=ColorTranslator.FromHtml(style.Accent);
            var fill=Color.FromArgb((int)(255*style.Opacity/100f),surface);
            Color inner=Blend(surface,ink,.09f),muted=Blend(surface,ink,.73f);
            float pad=Math.Min(29,9+style.Padding*.6f),right=w-pad,r=Math.Min(style.Radius,50);
            if(style.Surface=="indicators"){
                Meter(g,0,"\uE767","Volume","64",.64f,pad,r,fill,line,ink,muted,accent,inner);
                Meter(g,74,"\uE706","Brightness","38",.38f,pad,r,fill,line,ink,muted,accent,inner);
            }else{
                Surface.PaintShape(g,new RectangleF(.75f,.75f,w-1.5f,h-1.5f),r,fill,line);
                if(style.Surface=="start"){
                    float y=pad;
                    if(!style.HideSearch){
                        Surface.PaintShape(g,new RectangleF(pad,y,w-pad*2,26),10,inner,line);
                        TextAt(g,"\uE721",icons,muted,pad+7,y,21,26);
                        TextAt(g,"Search apps",body,ink,pad+25,y,right-pad-24,26);y+=36;
                    }
                    TextAt(g,"Pinned",heading,ink,pad,y,w-pad*2,19);y+=24;
                    string[] apps={"Files","Settings","Photos","Clock","Calendar","Notepad"};
                    string[] glyphs={"\uE8B7","\uE713","\uEB9F","\uE823","\uE787","\uE8A5"};
                    int cols=style.PinnedColumns>0?style.PinnedColumns:3;
                    float cw=(w-pad*2)/cols;
                    int rows=style.HideRecommended?3:2;
                    for(int i=0;i<Math.Min(rows*cols,apps.Length);i++){
                        float x=pad+(i%cols)*cw,top=y+(i/cols)*37;
                        TextAt(g,glyphs[i],icons,accent,x,top,cw,21,true);
                        if(!style.HideLabels)TextAt(g,apps[i],small,ink,x,top+19,cw,17,true);
                    }
                    if(!style.HideRecommended){
                        float top=Math.Max(y+Math.Min(rows,(apps.Length+cols-1)/cols)*37+4,h-69);
                        TextAt(g,"Recommended",heading,ink,pad,top,w-pad*2,19);
                        TextAt(g,"\uE8A5",icons,accent,pad,top+24,23,23);
                        TextAt(g,"Meeting notes",body,ink,pad+30,top+23,w-pad*2-31,22);
                    }
                }else if(style.Surface=="quick-settings"){
                    float cell=(w-2*pad-12)/3;
                    string[] glyphs={"\uE701","\uE702","\uE709"},labels={"Wi-Fi","Bluetooth","Flight mode"};
                    for(int i=0;i<3;i++){
                        float x=pad+i*(cell+6);
                        Surface.PaintShape(g,new RectangleF(x,pad,cell,30),Math.Min(13,r),inner,line);
                        TextAt(g,glyphs[i],icons,ink,x,pad,cell,30,true);
                        if(!style.HideLabels)TextAt(g,labels[i],small,ink,x,pad+32,cell,16,true);
                    }
                    float top=pad+(style.HideLabels?47:62),length=w-2*pad-32;
                    foreach(bool brightness in new[]{true,false}){
                        TextAt(g,brightness?"\uE706":"\uE767",icons,ink,pad,top-11,23,22);
                        float weight=style.MeterThickness;
                        Surface.PaintShape(g,new RectangleF(pad+30,top-weight/2,length,weight),weight/2,line,Color.Transparent);
                        Surface.PaintShape(g,new RectangleF(pad+30,top-weight/2,length*(brightness?.6f:.38f),weight),weight/2,accent,Color.Transparent);
                        top+=27;
                    }
                    if(!style.HideMedia){
                        Surface.PaintShape(g,new RectangleF(pad,h-pad-29,w-pad*2,29),Math.Min(13,r),inner,line);
                        TextAt(g,"\uE768",icons,ink,pad+6,h-pad-29,21,29);TextAt(g,"Media controls",body,ink,pad+34,h-pad-29,w-pad*2-36,29);
                    }
                }else{
                    float y=pad;
                    TextAt(g,"Notifications",heading,ink,pad,y,w-pad*2,20);y+=29;
                    Surface.PaintShape(g,new RectangleF(pad,y,w-pad*2,59),Math.Min(13,r),inner,line);
                    TextAt(g,"\uE787",icons,accent,pad+9,y+7,22,24);
                    TextAt(g,"Calendar",small,muted,pad+34,y+6,w-pad*2-37,21);
                    TextAt(g,"Meeting in 10 minutes",body,ink,pad+10,y+29,w-pad*2-18,22);
                    if(!style.HideCalendar){
                        y+=68;TextAt(g,"November",heading,ink,pad,y,w-pad*2,22);
                        for(int i=0;i<7;i++){
                            float cw=(w-pad*2)/7, x=pad+i*cw;
                            if(i==3)Surface.PaintShape(g,new RectangleF(x+(cw-23)/2,y+27,23,23),11,accent,Color.Transparent);
                            TextAt(g,(18+i).ToString(),small,i==3?surface:ink,x,y+27,cw,23,true);
                        }
                    }
                    if(!style.HideFocus)TextAt(g,"Focus",body,muted,pad,h-pad-22,w-pad*2,22);
                }
            }
            g.Restore(initial);
        }
        void Meter(Graphics g,float y,string glyph,string name,string value,float fraction,float pad,float radius,Color fill,Color line,Color ink,Color muted,Color accent,Color rail)
        {
            Surface.PaintShape(g,new RectangleF(.75f,y+.75f,250.5f,56.5f),Math.Min(radius,29),fill,line);
            TextAt(g,glyph,icons,accent,pad,y+10,25,37);TextAt(g,name,small,muted,pad+31,y+7,125,19);
            TextAt(g,value,heading,ink,208,y+9,28,35,true);
            float x=pad+31,width=197-x,h=Math.Min(14,style.MeterThickness),top=y+34-h/2;
            Surface.PaintShape(g,new RectangleF(x,top,width,h),h/2,rail,Color.Transparent);
            Surface.PaintShape(g,new RectangleF(x,top,width*fraction,h),h/2,accent,Color.Transparent);
        }
    }
}
