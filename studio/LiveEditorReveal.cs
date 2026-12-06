using System;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;

namespace DesktopStudio
{
    // The live editor's entry and exit: a soft, glowing front sweeps down the whole screen and
    // reveals the editor over a capture of the desktop as it looked a moment before.
    //
    // The pixel shader is compiled ahead of time (ps_2_0, which WPF can also run in software)
    // and kept here as bytecode, so building Studio needs no shader toolchain. Its source:
    //
    //   sampler2D input  : register(s0);   // the live editor (implicit input)
    //   sampler2D before : register(s1);   // the desktop as it looked before the editor opened
    //   float progress   : register(c0);   // 0 = nothing revealed, 1 = fully revealed
    //   float4 glow      : register(c1);   // accent colour of the front
    //   float aspect     : register(c2);   // width / height, keeps the ripple even on wide screens
    //
    //   float4 main(float2 uv : TEXCOORD) : COLOR
    //   {
    //       const float feather = 0.075;
    //       float front = progress * (1.0 + 2.0 * feather) - feather;
    //       float ripple = sin(uv.x * aspect * 7.0 + progress * 6.0) * 0.010
    //                    + sin(uv.x * aspect * 19.0 - progress * 9.0) * 0.003;
    //       float d = (uv.y - front - ripple) / feather;          // < 0: revealed
    //       float band = exp(-d * d * 3.0);                        // wide halo around the front
    //       float core = exp(-d * d * 60.0);                       // thin bright edge
    //       float2 lift = float2(0.0, band * 0.022 * (1.0 - progress));
    //       float split = band * 0.0035;
    //       float4 now;
    //       now.r = tex2D(input, uv - lift + float2(split, 0.0)).r;
    //       float4 mid = tex2D(input, uv - lift);
    //       now.g = mid.g;
    //       now.b = tex2D(input, uv - lift - float2(split, 0.0)).b;
    //       now.a = mid.a;
    //       float4 old = tex2D(before, uv);
    //       float shown = saturate(0.5 - d);
    //       float4 c = lerp(old, now, shown);
    //       float fade = 1.0 - progress * progress;
    //       c.rgb += glow.rgb * (band * 0.55 + core * 0.9) * fade;
    //       return c;
    //   }
    //
    // Rebuild with: fxc /T ps_2_0 /E main /O3 /Fo reveal.ps reveal.hlsl, then base64 the .ps file.
    internal sealed class RevealEffect : ShaderEffect
    {
        const string Bytecode=
            "AAL///7/RwBDVEFCHAAAAPAAAAAAAv//BQAAABwAAAAAgQAA6QAAAIAAAAACAAIAAQAKAIgAAAAAAAAAmAAAAAMAAQABAAYAoAAAAAAAAACwAAAAAgABAAEA"+
            "BgC4AAAAAAAAAMgAAAADAAAAAQACANAAAAAAAAAA4AAAAAIAAAABAAIAiAAAAAAAAABhc3BlY3QAqwAAAwABAAEAAQAAAAAAAABiZWZvcmUAqwQADAABAAEA"+
            "AQAAAAAAAABnbG93AKurqwEAAwABAAQAAQAAAAAAAABpbnB1dACrqwQADAABAAEAAQAAAAAAAABwcm9ncmVzcwBwc18yXzAATWljcm9zb2Z0IChSKSBITFNM"+
            "IFNoYWRlciBDb21waWxlciAxMC4xAFEAAAUDAA+gMzOTP5qZmb0AAMBAAADgQFEAAAUEAA+gAAAQQQAAmEGmm0Q7CtcjPFEAAAUFAA+gg/kiPgAAAD/bD8lA"+
            "2w9JwFEAAAUGAA+gVVVVQax/ikCXH61CWDm0PFEAAAUHAA+gAACAP0JgZTsAAACAAAAAAFEAAAUIAA+gVVVVQQAAAD9mZmY/zcwMP1EAAAUJAA+gAQ3QtWEL"+
            "trerqio7iYiIOVEAAAUKAA+gq6qqvAAAAL4AAIA/AAAAPx8AAAIAAACAAAADsB8AAAIAAACQAAgPoB8AAAIAAACQAQgPoAEAAAIAAAiAAAAAoAUAAAMAAAGA"+
            "AAD/gAQAAKAFAAADAAACgAAAALACAACgBAAABAAAAYAAAFWABABVoAAAAIEEAAAEAAABgAAAAIAFAACgBQBVoBMAAAIAAAGAAAAAgAQAAAQAAAGAAAAAgAUA"+
            "qqAFAP+gJQAABAEAAoAAAACACQDkoAoA5KAFAAADAAABgAEAVYAEAKqgBQAAAwAABIAAAP+AAwCqoAQAAAQAAAKAAABVgAMA/6AAAKqABAAABAAAAoAAAFWA"+
            "BQAAoAUAVaATAAACAAACgAAAVYAEAAAEAAACgAAAVYAFAKqgBQD/oCUAAAQBAAKAAABVgAkA5KAKAOSgBAAABAAAAYABAFWABAD/oAAAAIAEAAAEAAACgAAA"+
            "/4ADAACgAwBVoAIAAAMAAAKAAABVgQAAVbACAAADAAABgAAAAIEAAFWABAAABAAAEoAAAACACAAAoQgAVaAFAAADAAABgAAAAIAGAACgBQAAAwAAAYAAAACA"+
            "AAAAgQUAAAMAAASAAAAAgAYAVaAFAAADAAABgAAAAIAGAKqgDgAAAgAAAYAAAACABQAAAwAAAYAAAACACACqoA4AAAIAAASAAACqgAUAAAMBAAGAAACqgAYA"+
            "/6ACAAADAQACgAAA/4EHAACgBQAAAwEAAYABAFWAAQAAgAEAAAIBAAKAAQAAgQEAAAIBAAGABwCqoAIAAAMBAAOAAQDkgAAA5LAFAAADAgABgAAAqoAHAFWg"+
            "AQAAAgIAAoAHAP+gAgAAAwMAA4ABAOSAAgDkgAIAAAMCAAOAAQDkgAIA5IFCAAADAQAPgAEA5IAACOSgQgAAAwIAD4ACAOSAAAjkoEIAAAMDAA+AAwDkgAAI"+
            "5KBCAAADBAAPgAAA5LABCOSgAQAAAgMACoABAOSABAAABAAAAYAAAKqACAD/oAAAAIAFAAADAQAHgAAAAIABAOSgAQAAAgMABIACAKqAEgAABAIAD4AAAFWA"+
            "AwDkgAQA5IAEAAAEAQAIgAAA/4AAAP+BBwAAoAQAAAQCAAeAAQDkgAEA/4ACAOSAAQAAAgAID4ACAOSA//8AAA==";
        static PixelShader shader;
        static PixelShader Shader()
        {
            if(shader!=null)return shader;
            var ps=new PixelShader();
            ps.SetStreamSource(new MemoryStream(Convert.FromBase64String(Bytecode)));
            ps.Freeze();
            return shader=ps;
        }

        internal static readonly DependencyProperty InputProperty=RegisterPixelShaderSamplerProperty("Input",typeof(RevealEffect),0);
        internal static readonly DependencyProperty BeforeProperty=RegisterPixelShaderSamplerProperty("Before",typeof(RevealEffect),1);
        internal static readonly DependencyProperty ProgressProperty=DependencyProperty.Register("Progress",typeof(double),typeof(RevealEffect),
            new UIPropertyMetadata(0.0,PixelShaderConstantCallback(0)));
        internal static readonly DependencyProperty GlowProperty=DependencyProperty.Register("Glow",typeof(Color),typeof(RevealEffect),
            new UIPropertyMetadata(Colors.White,PixelShaderConstantCallback(1)));
        internal static readonly DependencyProperty AspectProperty=DependencyProperty.Register("Aspect",typeof(double),typeof(RevealEffect),
            new UIPropertyMetadata(1.6,PixelShaderConstantCallback(2)));

        internal RevealEffect()
        {
            PixelShader=Shader();
            UpdateShaderValue(InputProperty);UpdateShaderValue(BeforeProperty);
            UpdateShaderValue(ProgressProperty);UpdateShaderValue(GlowProperty);UpdateShaderValue(AspectProperty);
        }
        internal Brush Input{get{return (Brush)GetValue(InputProperty);}set{SetValue(InputProperty,value);}}
        internal Brush Before{get{return (Brush)GetValue(BeforeProperty);}set{SetValue(BeforeProperty,value);}}
        internal double Progress{get{return (double)GetValue(ProgressProperty);}set{SetValue(ProgressProperty,value);}}
        internal Color Glow{get{return (Color)GetValue(GlowProperty);}set{SetValue(GlowProperty,value);}}
        internal double Aspect{get{return (double)GetValue(AspectProperty);}set{SetValue(AspectProperty,value);}}

        // Hardware ps_2_0 support; without it the sweep falls back to an animated opacity mask.
        internal static bool HardwareAvailable
        {
            get{
                try{return (RenderCapability.Tier>>16)>=2 && RenderCapability.IsPixelShaderVersionSupported(2,0);}
                catch(Exception){return false;}
            }
        }
    }

    // Drives the sweep on the overlay's root. "Before" is the desktop capture under the overlay;
    // without one (renders, tests) the front sweeps over black.
    internal sealed class LiveReveal
    {
        readonly Grid root;
        readonly FrameworkElement content;
        readonly Brush before;
        readonly Color glow;
        RevealEffect effect;
        Image underlay;
        Rectangle band;
        LinearGradientBrush mask;
        EventHandler tick;
        bool running;

        internal const int EnterMilliseconds=540, ExitMilliseconds=230;

        internal LiveReveal(Grid root,FrameworkElement content,BitmapSource capture,Color glow)
        {
            this.root=root;this.content=content;this.glow=glow;
            // A shader sampler takes only image, visual or cache brushes: without a capture, a black pixel.
            if(capture==null){
                capture=BitmapSource.Create(1,1,96,96,PixelFormats.Bgra32,null,new byte[]{0,0,0,255},4);
                capture.Freeze();
            }
            var brush=new ImageBrush(capture){Stretch=Stretch.Fill};brush.Freeze();before=brush;
        }

        // Windows "Animation effects" off (or high contrast) opens and closes the editor at once.
        internal static bool MotionAllowed{get{return SystemParameters.ClientAreaAnimation && !SystemParameters.HighContrast;}}
        internal bool UsesShader{get{return effect!=null;}}
        internal bool Running{get{return running;}}

        // Shows the sweep frozen at `progress` (0..1): the first frame, and renders.
        internal void Pose(double progress,bool shader)
        {
            Install(shader);
            Apply(progress);
        }

        void Install(bool shader)
        {
            if(effect!=null || mask!=null)return;
            if(shader){
                double w=root.ActualWidth>0?root.ActualWidth:root.Width,h=root.ActualHeight>0?root.ActualHeight:root.Height;
                effect=new RevealEffect{Before=before,Glow=Color.FromArgb(255,(byte)(glow.R*.85),(byte)(glow.G*.85),(byte)(glow.B*.85)),
                    Aspect=w>0 && h>0 && !Double.IsNaN(w+h)?w/h:1.6};
                root.Effect=effect;
                return;
            }
            // Fallback: the editor appears behind a moving gradient edge with a glowing band.
            var capture=before as ImageBrush;
            if(capture!=null){
                underlay=new Image{Source=capture.ImageSource,Stretch=Stretch.Fill,IsHitTestVisible=false};
                Panel.SetZIndex(underlay,-100);root.Children.Insert(0,underlay);
            }
            mask=new LinearGradientBrush{StartPoint=new Point(0,0),EndPoint=new Point(0,1)};
            mask.GradientStops.Add(new GradientStop(Colors.Black,0));
            mask.GradientStops.Add(new GradientStop(Colors.Transparent,0));
            content.OpacityMask=mask;
            var fill=new LinearGradientBrush{StartPoint=new Point(0,0),EndPoint=new Point(0,1)};
            fill.GradientStops.Add(new GradientStop(Color.FromArgb(0,glow.R,glow.G,glow.B),0));
            fill.GradientStops.Add(new GradientStop(Color.FromArgb(150,glow.R,glow.G,glow.B),.5));
            fill.GradientStops.Add(new GradientStop(Color.FromArgb(0,glow.R,glow.G,glow.B),1));
            band=new Rectangle{Fill=fill,Height=90,VerticalAlignment=VerticalAlignment.Top,IsHitTestVisible=false,RenderTransform=new TranslateTransform()};
            Panel.SetZIndex(band,100);root.Children.Add(band);
        }

        void Apply(double p)
        {
            p=Math.Max(0,Math.Min(1,p));
            if(effect!=null){effect.Progress=p;return;}
            if(mask==null)return;
            const double feather=.06;
            double front=p*(1+2*feather)-feather;
            mask.GradientStops[0].Offset=Math.Max(0,front-feather);
            mask.GradientStops[1].Offset=Math.Max(0,front+feather);
            double height=root.ActualHeight>0?root.ActualHeight:root.Height;
            ((TranslateTransform)band.RenderTransform).Y=front*height-band.Height/2;
            band.Opacity=1-p*p;
        }

        // Runs the sweep from `from` to `to`; `done` runs once it has finished (at once without motion).
        internal void Run(double from,double to,int milliseconds,bool shader,Action done)
        {
            if(!MotionAllowed || milliseconds<=0){Remove();if(done!=null)done();return;}
            Install(shader);
            Stop();
            running=true;
            var start=DateTime.UtcNow;
            bool opening=to>from;
            // One clock for both paths: eased in and out when opening, accelerating away when closing.
            tick=delegate{
                double t=Math.Min(1,(DateTime.UtcNow-start).TotalMilliseconds/milliseconds);
                double eased=opening?(t<.5?4*t*t*t:1-Math.Pow(-2*t+2,3)/2):t*t;
                Apply(from+(to-from)*eased);
                if(t<1)return;
                Stop();
                if(to>=1)Remove();
                if(done!=null)done();
            };
            Apply(from);
            CompositionTarget.Rendering+=tick;
        }

        void Stop()
        {
            if(tick!=null){CompositionTarget.Rendering-=tick;tick=null;}
            running=false;
        }

        // Leaves the editor fully shown with no effect, so dragging pays nothing for the sweep.
        internal void Remove()
        {
            Stop();
            if(effect!=null){root.Effect=null;effect=null;}
            if(mask!=null){content.OpacityMask=null;mask=null;}
            if(band!=null){root.Children.Remove(band);band=null;}
            if(underlay!=null){root.Children.Remove(underlay);underlay=null;}
        }
    }
}
