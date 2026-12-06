using System;
using System.Collections.Generic;
using System.Linq;
using System.Windows;
using System.Windows.Media;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // Joined desktop cards, as the runtime draws them (runtime/widget_joins.hpp). Two free cards on
    // the same display and surface whose edges touch (within about one DIP) and share at least a
    // quarter of the shorter edge (16 DIP or more) melt into one card split in two: corners on the
    // shared side square off where the neighbour covers them, the stroke along the shared span is
    // not drawn, and the upper or left card draws a faint divider.
    //
    // Joins are derived from geometry; the profile stores nothing. Dragging a joined card moves the
    // whole group (in the runtime, Ctrl tears one card off); Detach in the inspector nudges a card
    // away. All values here are monitor DIPs.
    internal enum JoinSide { Left = 0, Top = 1, Right = 2, Bottom = 3 }

    internal struct JoinSpan
    {
        internal double Begin, End; // along the side from the card's left or top edge
        internal string Id;
    }

    internal struct JoinOpening
    {
        internal JoinSide Side;
        internal double Begin, End;
    }

    internal sealed class CardJoins
    {
        internal readonly List<JoinSpan>[] Sides = { new List<JoinSpan>(), new List<JoinSpan>(), new List<JoinSpan>(), new List<JoinSpan>() };
        internal bool Any { get { return Sides.Any(s => s.Count > 0); } }
        internal IEnumerable<KeyValuePair<JoinSide, JoinSpan>> All
        {
            get { for (int s = 0; s < 4; s++) foreach (var span in Sides[s]) yield return new KeyValuePair<JoinSide, JoinSpan>((JoinSide)s, span); }
        }
    }

    internal static class WidgetJoins
    {
        internal const double Tolerance = 1.01;
        // Cards within this distance across the other axis are neighbours for snapping priority.
        internal const double NeighbourReach = 48;
        internal static double MinimumOverlap(double shorter) { return Math.Max(16, shorter / 4); }
        internal static bool Joinable(string surface) { return surface == "desktop" || surface == "pinned"; }
        internal static double CrossGap(double a0, double a1, double b0, double b1) { return Math.Max(0, Math.Max(a0, b0) - Math.Min(a1, b1)); }

        internal sealed class Card
        {
            internal string Id, Surface;
            internal Rect Rect;
        }

        internal static CardJoins Find(Card me, IEnumerable<Card> all)
        {
            var joins = new CardJoins();
            if (!Joinable(me.Surface) || me.Rect.IsEmpty) return joins;
            var a = me.Rect;
            foreach (var other in all)
            {
                if (other.Id == me.Id || other.Surface != me.Surface || other.Rect.IsEmpty) continue;
                var b = other.Rect;
                double overlapY = Math.Min(a.Bottom, b.Bottom) - Math.Max(a.Top, b.Top);
                double overlapX = Math.Min(a.Right, b.Right) - Math.Max(a.Left, b.Left);
                if (overlapY >= MinimumOverlap(Math.Min(a.Height, b.Height)))
                {
                    var span = new JoinSpan { Begin = b.Top - a.Top, End = b.Bottom - a.Top, Id = other.Id };
                    if (Math.Abs(a.Right - b.Left) <= Tolerance) joins.Sides[(int)JoinSide.Right].Add(span);
                    else if (Math.Abs(a.Left - b.Right) <= Tolerance) joins.Sides[(int)JoinSide.Left].Add(span);
                }
                if (overlapX >= MinimumOverlap(Math.Min(a.Width, b.Width)))
                {
                    var span = new JoinSpan { Begin = b.Left - a.Left, End = b.Right - a.Left, Id = other.Id };
                    if (Math.Abs(a.Bottom - b.Top) <= Tolerance) joins.Sides[(int)JoinSide.Bottom].Add(span);
                    else if (Math.Abs(a.Top - b.Bottom) <= Tolerance) joins.Sides[(int)JoinSide.Top].Add(span);
                }
            }
            foreach (var side in joins.Sides) side.Sort((x, y) => x.Begin.CompareTo(y.Begin));
            return joins;
        }

        // Top-left, top-right, bottom-right, bottom-left.
        internal static bool[] SquareCorners(CardJoins joins, double width, double height, double radius)
        {
            double reach = radius + .5;
            Func<JoinSide, bool, double, bool> touches = (side, nearEnd, length) =>
                joins.Sides[(int)side].Any(s => nearEnd ? s.Begin < reach : s.End > length - reach);
            return new[]{
                touches(JoinSide.Top, true, width) || touches(JoinSide.Left, true, height),
                touches(JoinSide.Top, false, width) || touches(JoinSide.Right, true, height),
                touches(JoinSide.Bottom, false, width) || touches(JoinSide.Right, false, height),
                touches(JoinSide.Bottom, true, width) || touches(JoinSide.Left, false, height)};
        }
        internal static double[] CornerRadii(CardJoins joins, double width, double height, double radius)
        {
            radius = Math.Max(0, Math.Min(radius, Math.Min(width, height) / 2));
            var square = SquareCorners(joins, width, height, radius);
            return square.Select(s => s ? 0 : radius).ToArray();
        }
        // The shared span less one stroke at each end, so both cards' outer strokes meet cleanly.
        internal static List<JoinOpening> Openings(CardJoins joins, double width, double height, double border)
        {
            var list = new List<JoinOpening>();
            foreach (var pair in joins.All)
            {
                double length = pair.Key == JoinSide.Top || pair.Key == JoinSide.Bottom ? width : height;
                double begin = Math.Max(0, pair.Value.Begin) + border, end = Math.Min(length, pair.Value.End) - border;
                if (end > begin) list.Add(new JoinOpening { Side = pair.Key, Begin = begin, End = end });
            }
            return list;
        }
        internal static bool StrokeHidden(CardJoins joins, JoinSide side, double along, double width, double height, double border)
        {
            return Openings(joins, width, height, border).Any(o => o.Side == side && along > o.Begin && along < o.End);
        }

        internal static Geometry CornerPath(Rect r, double[] radii)
        {
            double limit = Math.Max(0, Math.Min(r.Width, r.Height) / 2);
            Func<int, double> rad = i => Math.Max(0, Math.Min(limit, radii[i]));
            var g = new StreamGeometry();
            using (var c = g.Open())
            {
                c.BeginFigure(new Point(r.Left + rad(0), r.Top), true, true);
                Action<Point, double> arc = (to, radius) => {
                    if (radius <= 0) c.LineTo(to, true, false);
                    else c.ArcTo(to, new Size(radius, radius), 0, false, SweepDirection.Clockwise, true, false);
                };
                c.LineTo(new Point(r.Right - rad(1), r.Top), true, false);
                arc(new Point(r.Right, r.Top + rad(1)), rad(1));
                c.LineTo(new Point(r.Right, r.Bottom - rad(2)), true, false);
                arc(new Point(r.Right - rad(2), r.Bottom), rad(2));
                c.LineTo(new Point(r.Left + rad(3), r.Bottom), true, false);
                arc(new Point(r.Left, r.Bottom - rad(3)), rad(3));
                c.LineTo(new Point(r.Left, r.Top + rad(0)), true, false);
                arc(new Point(r.Left + rad(0), r.Top), rad(0));
            }
            g.Freeze();
            return g;
        }

        internal static List<string> Group(string start, IDictionary<string, CardJoins> joins)
        {
            var group = new List<string> { start };
            for (int i = 0; i < group.Count; i++)
            {
                CardJoins j;
                if (!joins.TryGetValue(group[i], out j)) continue;
                foreach (var pair in j.All) if (!group.Contains(pair.Value.Id)) group.Add(pair.Value.Id);
            }
            return group;
        }

        // "below" when the neighbour sits under this card, and so on.
        internal static string Where(JoinSide side)
        {
            switch (side) { case JoinSide.Top: return "above"; case JoinSide.Bottom: return "below"; case JoinSide.Left: return "to the left"; default: return "to the right"; }
        }

        static void Check(bool ok, string message) { if (!ok) throw new InvalidOperationException("Widget joins: " + message); }
        static Card C(string id, double x, double y, double w, double h, string surface = "desktop")
        { return new Card { Id = id, Surface = surface, Rect = new Rect(x, y, w, h) }; }
        static CardJoins J(string id, params Card[] cards) { return Find(cards.First(c => c.Id == id), cards); }

        internal static void SelfTest()
        {
            var a = C("a", 0, 0, 200, 100);
            var stack = J("a", a, C("b", 0, 100, 200, 80));
            Check(stack.Sides[(int)JoinSide.Bottom].Count == 1 && stack.Sides[(int)JoinSide.Top].Count == 0 &&
                  stack.Sides[(int)JoinSide.Left].Count == 0 && stack.Sides[(int)JoinSide.Right].Count == 0, "stacked cards join on the shared side only");
            Check(J("a", a, C("b", 200, 10, 120, 100)).Sides[(int)JoinSide.Right].Count == 1, "side by side");
            Check(J("a", a, C("b", 0, 100.8, 200, 80)).Any && !J("a", a, C("b", 0, 103, 200, 80)).Any, "one DIP tolerance");
            Check(!J("a", a, C("b", 200, 100, 100, 80)).Any && !J("a", a, C("b", 190, 100, 210, 80)).Any, "corner or sliver only");
            Check(!J("a", a, C("b", 0, 100, 200, 80, "top")).Any && !J("a", a, C("b", 0, 100, 200, 80, "pinned")).Any, "other surfaces");
            var full = CornerRadii(stack, 200, 100, 22);
            Check(full[0] == 22 && full[1] == 22 && full[2] == 0 && full[3] == 0, "full overlap squares the shared corners");
            var narrowCards = new[] { a, C("b", 50, 100, 100, 80) };
            var wide = CornerRadii(J("a", narrowCards), 200, 100, 22);
            var under = CornerRadii(J("b", narrowCards), 100, 80, 22);
            Check(wide.All(r => r == 22) && under[0] == 0 && under[1] == 0 && under[2] == 22 && under[3] == 22, "partial overlap keeps outer corners round");
            var offsetCards = new[] { a, C("b", 100, 100, 200, 80) };
            var upper = CornerRadii(J("a", offsetCards), 200, 100, 22);
            var lower = CornerRadii(J("b", offsetCards), 200, 80, 22);
            Check(upper[2] == 0 && upper[3] == 22 && lower[0] == 0 && lower[1] == 22, "offset squares only the covered ends");
            var openings = Openings(J("a", narrowCards), 200, 100, 2);
            Check(openings.Count == 1 && openings[0].Side == JoinSide.Bottom && openings[0].Begin == 52 && openings[0].End == 148, "opening spans the overlap");
            var narrow = J("a", narrowCards);
            Check(StrokeHidden(narrow, JoinSide.Bottom, 100, 200, 100, 2) && !StrokeHidden(narrow, JoinSide.Bottom, 40, 200, 100, 2) &&
                  !StrokeHidden(narrow, JoinSide.Top, 100, 200, 100, 2) && !StrokeHidden(narrow, JoinSide.Left, 50, 200, 100, 2), "stroke hidden only on the joined side");
            var chain = new[] { a, C("b", 0, 100, 200, 80), C("c", 200, 100, 100, 80), C("far", 600, 0, 100, 100) };
            var map = chain.ToDictionary(c => c.Id, c => Find(c, chain));
            var group = Group("a", map);
            Check(group.Count == 3 && !group.Contains("far"), "groups follow joins");
            // Snapping priority: a 211 card under a 216 card lines up right edges, not centers.
            var settings = new DragSnapSettings();
            var neighbour = new[] { new Rect(100, 300, 216, 96) };
            Check(Editor.SnapForTest(103.8, 2000, 211, settings, neighbour, 400, 143) == 105, "edge alignment beats a card's center");
            var both = new[] { new Rect(100, 300, 216, 96), new Rect(100, 1200, 218, 96) };
            Check(Editor.SnapForTest(106.5, 2000, 211, settings, both, 400, 143) == 105, "a neighbour beats a distant card");
            Check(Editor.SnapForTest(106.5, 2000, 211, settings, both, 900, 143) == 107, "distant cards still snap alone");
        }
    }

    // Studio preview: the cards' faces with joins, and the editor's part (joins per paint,
    // group drags, Detach).
    internal sealed partial class WidgetArt
    {
        CardJoins joins;
        internal CardJoins Joins
        {
            get { return joins; }
            set { if (joins == null && (value == null || !value.Any)) return; joins = value != null && value.Any ? value : null; InvalidateVisual(); }
        }
        bool Joined { get { return joins != null && !compact; } }

        Geometry JoinedSilhouette(Geometry rounded, Rect silhouette, double radius)
        {
            if (!Joined) return rounded;
            return WidgetJoins.CornerPath(silhouette, WidgetJoins.CornerRadii(joins, silhouette.Width, silhouette.Height, radius));
        }
        // Paints the joined face: outline, face, the shared spans open, a divider on the bottom
        // and right seams. False when the card has no joins (the caller draws the rounded card).
        bool PaintJoinedFace(Brush fill, Brush border, Rect centerline, double radius, double weight)
        {
            if (!Joined) return false;
            var outer = centerline; outer.Inflate(weight / 2, weight / 2);
            double r = radius > 0 ? radius + weight / 2 : 0;
            var radii = WidgetJoins.CornerRadii(joins, outer.Width, outer.Height, r);
            dc.DrawGeometry(border, null, WidgetJoins.CornerPath(outer, radii));
            var inner = outer; inner.Inflate(-weight, -weight);
            if (inner.Width > 0 && inner.Height > 0)
                dc.DrawGeometry(fill, null, WidgetJoins.CornerPath(inner, radii.Select(x => Math.Max(0, x - weight)).ToArray()));
            var solidFill = fill as SolidColorBrush; var solidBorder = border as SolidColorBrush;
            Brush divider = solidFill != null && solidBorder != null ? Solid(Mix(solidFill.Color, solidBorder.Color, .55)) : border;
            foreach (var o in WidgetJoins.Openings(joins, outer.Width, outer.Height, weight))
            {
                Rect gap;
                switch (o.Side)
                {
                    case JoinSide.Top: gap = new Rect(outer.Left + o.Begin, outer.Top, o.End - o.Begin, weight); break;
                    case JoinSide.Bottom: gap = new Rect(outer.Left + o.Begin, outer.Bottom - weight, o.End - o.Begin, weight); break;
                    case JoinSide.Left: gap = new Rect(outer.Left, outer.Top + o.Begin, weight, o.End - o.Begin); break;
                    default: gap = new Rect(outer.Right - weight, outer.Top + o.Begin, weight, o.End - o.Begin); break;
                }
                dc.DrawRectangle(fill, null, gap);
                if (o.Side != JoinSide.Bottom && o.Side != JoinSide.Right) continue;
                double hair = 1 / Math.Max(1e-3, pixelsY), inset = Math.Max(r, 10);
                double length = o.Side == JoinSide.Bottom ? outer.Width : outer.Height;
                double a = Math.Max(o.Begin, inset), b = Math.Min(o.End, length - inset);
                if (b - a < 8) continue;
                if (o.Side == JoinSide.Bottom) dc.DrawRectangle(divider, null, new Rect(outer.Left + a, outer.Bottom - hair, b - a, hair));
                else dc.DrawRectangle(divider, null, new Rect(outer.Right - 1 / Math.Max(1e-3, pixelsX), outer.Top + a, 1 / Math.Max(1e-3, pixelsX), b - a));
            }
            return true;
        }
    }

    internal sealed partial class Editor
    {
        readonly Dictionary<string, CardJoins> cardJoins = new Dictionary<string, CardJoins>();

        // After the desktop cards are drawn: work out which ones touch and give each its joins.
        void ApplyCardJoins(IEnumerable<Json> widgets)
        {
            cardJoins.Clear();
            var cards = new List<WidgetJoins.Card>();
            foreach (var w in widgets)
            {
                string id = Format.S(w, "id"), surface = Format.S(w, "surface");
                Rect r;
                if (!WidgetJoins.Joinable(surface) || !bounds.TryGetValue(id, out r) || ratio <= 0) continue;
                cards.Add(new WidgetJoins.Card { Id = id, Surface = surface, Rect = new Rect(r.X / ratio, r.Y / ratio, r.Width / ratio, r.Height / ratio) });
            }
            foreach (var card in cards)
            {
                var joins = WidgetJoins.Find(card, cards);
                if (joins.Any) cardJoins[card.Id] = joins;
                WidgetArt art;
                if (artwork.TryGetValue(card.Id, out art)) art.Joins = joins;
            }
        }

        // Joined cards that move with a desktop drag of `id` (not the card itself).
        List<string> JoinedWith(string id)
        {
            if (!cardJoins.ContainsKey(id)) return new List<string>();
            return WidgetJoins.Group(id, cardJoins).Where(x => x != id).ToList();
        }

        // Inspector, Placement: "Joined with CPU (below)" and a Detach button.
        void JoinedPlacement(Json w)
        {
            CardJoins joins;
            if (!cardJoins.TryGetValue(Format.S(w, "id"), out joins)) return;
            var parts = new List<string>();
            JoinSide first = JoinSide.Top; bool any = false;
            foreach (var pair in joins.All)
            {
                var other = Format.Each(layout).FirstOrDefault(x => Format.S(x, "id") == pair.Value.Id);
                if (other == null) continue;
                if (!any) { first = pair.Key; any = true; }
                parts.Add(Format.Label(Format.S(other, "type")) + " (" + WidgetJoins.Where(pair.Key) + ")");
            }
            if (!any) return;
            Explain("Joined with " + string.Join(", ", parts) + ". Dragging either card moves them together.");
            Button("Detach", () => Detach(w, first));
        }
        // Nudges the card 8 DIP away from the neighbour it is joined to, so the cards separate.
        void Detach(Json w, JoinSide side)
        {
            const int gap = 8;
            string axis = side == JoinSide.Top || side == JoinSide.Bottom ? "y" : "x";
            int step = side == JoinSide.Top || side == JoinSide.Left ? gap : -gap;
            int value = Format.N(w, axis, 0) + step;
            if (value < 0) { value = Format.N(w, axis, 0) + Math.Abs(step); }
            Change(() => w[axis] = value, "Detached " + Format.Label(Format.S(w, "type")) + " from the card " + WidgetJoins.Where(side) + ".");
        }

        // While a joined card is dragged on its own surface, the rest of its group follows the
        // ghost; elsewhere (onto a bar, outside the canvas) they stay put. Rect.Empty resets them.
        void MoveJoined(PreviewDrag d, Rect placement)
        {
            if (d.Joined.Count == 0) return;
            bool together = !placement.IsEmpty && !d.Resize && d.Surface == d.Source && !Format.IsBar(d.Surface);
            foreach (string id in d.Joined)
            {
                WidgetArt art;
                if (!artwork.TryGetValue(id, out art)) continue;
                if (together) art.RenderTransform = new TranslateTransform(placement.X - d.Original.X, placement.Y - d.Original.Y);
                else art.ClearValue(UIElement.RenderTransformProperty);
            }
        }
        // Stores the group at the dragged card's offset, in the same position reference.
        void CommitJoined(PreviewDrag d)
        {
            if (d.Joined.Count == 0 || Format.IsBar(d.Surface)) return;
            var area = PlacementArea(d.Reference);
            Func<Json, string, Rect, int> stored = (w, axis, r) =>
                Format.S(w, "positionReference", "work") == d.Reference ? Format.N(w, axis, 0) :
                LogicalDip(axis == "x" ? r.X / ratio - area.X : r.Y / ratio - area.Y);
            int dx = d.X - stored(d.Item, "x", d.Original), dy = d.Y - stored(d.Item, "y", d.Original);
            foreach (string id in d.Joined)
            {
                var w = Format.Each(layout).FirstOrDefault(x => Format.S(x, "id") == id);
                Rect r;
                if (w == null || !bounds.TryGetValue(id, out r)) continue;
                int width = LogicalDip(r.Width / ratio), height = LogicalDip(r.Height / ratio);
                w["x"] = Math.Max(0, Math.Min(LogicalDip(area.Width) - width, stored(w, "x", r) + dx));
                w["y"] = Math.Max(0, Math.Min(LogicalDip(area.Height) - height, stored(w, "y", r) + dy));
                if (d.Reference == "screen") w["positionReference"] = "screen"; else w.Remove("positionReference");
            }
        }

        internal static int SnapForTest(double raw, double span, int item, DragSnapSettings settings, Rect[] siblings, double crossStart, double crossLength)
        {
            return FindAxisSnap(raw, span, item, settings, false, siblings, true, 0, crossStart, crossLength).Position;
        }
    }
}
