using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

namespace DesktopStudio.Media
{
    // Timing quality of a transcript, best first in the fallback chain:
    // word-timed (enhanced LRC, KRC, YRC, LRCLIB lyricsfile, AMLL spans) → line-synced LRC → plain text.
    enum LyricTiming { None = 0, Line = 1, Word = 2 }

    // Converts provider-specific word-timed formats into enhanced LRC ("[mm:ss.xxx]<mm:ss.xxx>word ...").
    // Lyrics.Parse already turns <..> word stamps into Cue.Marks, which Session publishes as cueMarks
    // for the runtime widget, so every provider shares one stored and published format.
    static class LyricWordTiming
    {
        internal static string WordStamp(double milliseconds)
        {
            long ms = (long)Math.Round(Math.Max(0, milliseconds));
            return String.Format(CultureInfo.InvariantCulture, "<{0:00}:{1:00}.{2:000}>", ms / 60000, ms / 1000 % 60, ms % 1000);
        }

        // Word when most sung lines carry word stamps; Line when there are timed lines; otherwise None.
        internal static LyricTiming Level(string synced)
        {
            if (String.IsNullOrWhiteSpace(synced)) return LyricTiming.None;
            var cues = Lyrics.Parse(synced, "").Cues.Where(c => !String.IsNullOrWhiteSpace(c.Line)).ToList();
            if (cues.Count == 0) return LyricTiming.None;
            int worded = cues.Count(c => c.Marks != null && c.Marks.Count >= 2);
            return worded * 2 >= cues.Count ? LyricTiming.Word : LyricTiming.Line;
        }

        static string Line(double startMs, IEnumerable<KeyValuePair<double,string>> words)
        {
            var text = new StringBuilder(LyricProviders.Stamp(startMs));
            foreach (var word in words)
            {
                if (word.Value.Length == 0) continue;
                text.Append(WordStamp(word.Key)).Append(word.Value.Replace("\r", " ").Replace("\n", " "));
            }
            return text.ToString();
        }

        // Each stamp's word is the text up to the next stamp, so words may themselves contain brackets.
        static List<KeyValuePair<double,string>> Words(Regex stamp, string row, double origin)
        {
            var found = stamp.Matches(row).Cast<Match>().ToList();
            var words = new List<KeyValuePair<double,string>>();
            for (int i = 0; i < found.Count; i++)
            {
                int from = found[i].Index + found[i].Length, to = i + 1 < found.Count ? found[i + 1].Index : row.Length;
                words.Add(new KeyValuePair<double,string>(origin + Double.Parse(found[i].Groups[1].Value, CultureInfo.InvariantCulture), row.Substring(from, to - from)));
            }
            return words;
        }

        // NetEase YRC: "[lineStartMs,durationMs](wordStartMs,durationMs,0)word…". Word starts are absolute.
        static readonly Regex YrcLine = new Regex(@"^\[(\d{1,8}),(\d{1,8})\](.*)$", RegexOptions.Compiled);
        static readonly Regex YrcWord = new Regex(@"\((\d{1,8}),(\d{1,8}),-?\d{1,8}\)", RegexOptions.Compiled);
        internal static string NetEaseYrc(string yrc)
        {
            if (String.IsNullOrWhiteSpace(yrc)) return "";
            var lrc = new StringBuilder();
            foreach (string raw in yrc.Replace("\r", "").Split('\n'))
            {
                var line = YrcLine.Match(raw.Trim());
                if (!line.Success) continue; // JSON credit rows and blank lines.
                var words = Words(YrcWord, line.Groups[3].Value, 0);
                if (words.Count == 0) continue;
                lrc.AppendLine(Line(Double.Parse(line.Groups[1].Value, CultureInfo.InvariantCulture), words));
            }
            return lrc.ToString();
        }

        // Kugou KRC: "krc1" + XOR-obfuscated zlib stream. Rows are "[lineStartMs,durationMs]<offsetMs,durationMs,0>word…"
        // where word offsets are relative to the line start.
        static readonly byte[] KrcKey = { 64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105 };
        internal static string DecodeKrc(byte[] data)
        {
            if (data == null || data.Length < 7 || data[0] != 'k' || data[1] != 'r' || data[2] != 'c' || data[3] != '1') return null;
            var body = new byte[data.Length - 4];
            for (int i = 0; i < body.Length; i++) body[i] = (byte)(data[i + 4] ^ KrcKey[i % KrcKey.Length]);
            // zlib = 2-byte header + raw deflate + adler32. DeflateStream wants the raw part.
            if ((body[0] & 0x0f) != 8) return null;
            try
            {
                using (var input = new MemoryStream(body, 2, body.Length - 2))
                using (var inflate = new DeflateStream(input, CompressionMode.Decompress))
                using (var output = new MemoryStream())
                {
                    var chunk = new byte[8192]; int n;
                    while ((n = inflate.Read(chunk, 0, chunk.Length)) > 0)
                    {
                        if (output.Length + n > LyricProviders.MaxBytes) return null;
                        output.Write(chunk, 0, n);
                    }
                    return Encoding.UTF8.GetString(output.ToArray()).TrimStart('﻿');
                }
            }
            catch (InvalidDataException) { return null; }
        }
        // The inverse of DecodeKrc, for offline fixtures only.
        internal static byte[] EncodeKrc(string text)
        {
            var packed = new MemoryStream();
            packed.WriteByte(0x78); packed.WriteByte(0x9c);
            using (var deflate = new DeflateStream(packed, CompressionMode.Compress, true))
            { var bytes = Encoding.UTF8.GetBytes(text); deflate.Write(bytes, 0, bytes.Length); }
            packed.Write(new byte[4], 0, 4); // adler32 is not checked.
            var raw = packed.ToArray();
            var file = new byte[raw.Length + 4];
            file[0] = (byte)'k'; file[1] = (byte)'r'; file[2] = (byte)'c'; file[3] = (byte)'1';
            for (int i = 0; i < raw.Length; i++) file[i + 4] = (byte)(raw[i] ^ KrcKey[i % KrcKey.Length]);
            return file;
        }
        static readonly Regex KrcLine = new Regex(@"^\[(\d{1,8}),(\d{1,8})\](.*)$", RegexOptions.Compiled);
        static readonly Regex KrcWord = new Regex(@"<(\d{1,8}),(\d{1,8}),-?\d{1,8}>", RegexOptions.Compiled);
        internal static string KrcToLrc(string krc)
        {
            if (String.IsNullOrWhiteSpace(krc)) return "";
            var lrc = new StringBuilder();
            foreach (string raw in krc.Replace("\r", "").Split('\n'))
            {
                var line = KrcLine.Match(raw.Trim());
                if (!line.Success) continue; // [ti:], [language:] and other tags.
                double start = Double.Parse(line.Groups[1].Value, CultureInfo.InvariantCulture);
                var words = Words(KrcWord, line.Groups[3].Value, start);
                if (words.Count == 0) continue;
                lrc.AppendLine(Line(start, words));
            }
            return lrc.ToString();
        }

        // LRCLIB "lyricsfile" (YAML, present when hasWordSync is true). Only the subset LRCLIB writes is
        // understood: a top-level "lines:" list whose items have text/start_ms and an optional "words:" list.
        // Anything unexpected returns "" so the caller keeps the record's line-synced LRC.
        internal static string LrclibLyricsfile(string yaml)
        {
            if (String.IsNullOrWhiteSpace(yaml) || yaml.Length > LyricProviders.MaxBytes) return "";
            var lines = new List<KeyValuePair<double, List<KeyValuePair<double,string>>>>();
            double lineStart = -1; string lineText = null; List<KeyValuePair<double,string>> words = null;
            string wordText = null; double wordStart = -1;
            bool inLines = false;
            Action flushWord = () => {
                if (wordText != null && wordStart >= 0 && words != null) words.Add(new KeyValuePair<double,string>(wordStart, wordText));
                wordText = null; wordStart = -1;
            };
            Action flushLine = () => {
                flushWord();
                if (lineStart >= 0)
                {
                    // A row without words keeps only its line time (an empty-key entry marks untimed text).
                    var list = words != null && words.Count > 0 ? words
                        : (lineText ?? "").Length > 0 ? new List<KeyValuePair<double,string>> { new KeyValuePair<double,string>(-1, lineText) } : null;
                    if (list != null) lines.Add(new KeyValuePair<double, List<KeyValuePair<double,string>>>(lineStart, list));
                }
                lineStart = -1; lineText = null; words = null;
            };
            foreach (string raw in yaml.Replace("\r", "").Split('\n'))
            {
                if (raw.Trim().Length == 0) continue;
                int indent = raw.Length - raw.TrimStart(' ').Length;
                string row = raw.Trim();
                if (indent == 0 && !row.StartsWith("-"))
                {
                    if (inLines) { flushLine(); inLines = false; }
                    if (row == "lines:") inLines = true;
                    continue;
                }
                if (!inLines) continue;
                string key, value;
                bool item = row.StartsWith("- ");
                if (item) row = row.Substring(2).TrimStart();
                if (!Pair(row, out key, out value)) return "";
                if (item && indent == 0) { flushLine(); }
                else if (item && words != null) { flushWord(); }
                bool wordLevel = words != null && (item ? indent >= 2 : indent >= 4);
                if (wordLevel)
                {
                    if (key == "text") { if (!Scalar(value, out wordText)) return ""; }
                    else if (key == "start_ms") { if (!Number(value, out wordStart)) return ""; }
                    continue;
                }
                if (key == "text") { if (!Scalar(value, out lineText)) return ""; }
                else if (key == "start_ms") { if (!Number(value, out lineStart)) return ""; }
                else if (key == "words") { if (value.Length > 0 && value != "[]") return ""; words = new List<KeyValuePair<double,string>>(); }
            }
            if (inLines) flushLine();
            if (lines.Count == 0) return "";
            var lrc = new StringBuilder();
            foreach (var line in lines.OrderBy(l => l.Key))
                lrc.AppendLine(line.Value.Count == 1 && line.Value[0].Key < 0 ? LyricProviders.Stamp(line.Key) + line.Value[0].Value : Line(line.Key, line.Value));
            return lrc.ToString();
        }
        static bool Pair(string row, out string key, out string value)
        {
            key = value = "";
            int colon = row.IndexOf(':');
            if (colon <= 0) return false;
            key = row.Substring(0, colon).Trim();
            value = row.Substring(colon + 1).Trim();
            return key.All(c => Char.IsLetterOrDigit(c) || c == '_');
        }
        static bool Number(string value, out double ms)
        {
            return Double.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out ms) && ms >= 0 && ms < 86400000;
        }
        static bool Scalar(string value, out string text)
        {
            text = null;
            if (value.StartsWith("'"))
            {
                if (value.Length < 2 || !value.EndsWith("'")) return false; // A folded multi-line scalar.
                text = value.Substring(1, value.Length - 2).Replace("''", "'");
                return true;
            }
            if (value.StartsWith("\""))
            {
                if (value.Length < 2 || !value.EndsWith("\"")) return false;
                try { text = new JavaScriptSerializer().Deserialize<string>(value); return text != null; }
                catch (ArgumentException) { return false; }
                catch (InvalidOperationException) { return false; }
            }
            if (value == "|" || value == ">" || value.StartsWith("|") || value.StartsWith(">")) return false;
            text = value;
            return true;
        }

        internal static void SelfTest()
        {
            string yaml = "version: '1.0'\nmetadata:\n  title: T\n  duration_ms: 212000\nlines:\n- text: I want you\n  start_ms: 4917\n  end_ms: 6078\n  words:\n" +
                "  - text: 'I '\n    start_ms: 4917\n  - text: 'want '\n    start_ms: 5010\n  - text: you\n    start_ms: 5381\n" +
                "- text: '''Til I''m here'\n  start_ms: 9329\n  words:\n  - text: '''Til '\n    start_ms: 9329\n  - text: 'I''m '\n    start_ms: 9700\n  - text: here\n    start_ms: 9932\n" +
                "- text: no words here\n  start_ms: 12000\nplain: |\n  I want you\n";
            string lrc = LrclibLyricsfile(yaml);
            var parsed = Lyrics.Parse(lrc, "");
            Check(parsed.Cues.Count == 3 && parsed.Cues[0].Line == "I want you" && parsed.Cues[0].Marks.Count == 3 &&
                  parsed.Cues[0].Marks[1].Key == 2 && Math.Abs(parsed.Cues[0].Marks[1].Value - 5.010) < .001, "LRCLIB lyricsfile words");
            Check(parsed.Cues[1].Line == "'Til I'm here" && parsed.Cues[2].Line == "no words here" && parsed.Cues[2].Marks == null, "lyricsfile quoting and line-only rows");
            Check(Level(lrc) == LyricTiming.Word && Level("[00:01.00]a\n[00:02.00]b") == LyricTiming.Line && Level("") == LyricTiming.None, "timing levels");
            Check(LrclibLyricsfile("lines:\n- text: >\n    folded\n  start_ms: 1\n") == "", "unknown YAML falls back to line timing");

            string yrc = "{\"t\":0,\"c\":[{\"tx\":\"作词: \"},{\"tx\":\"X\"}]}\n[11460,2730](11460,210,0)I (11670,180,0)do (11850,120,0)(it)\n";
            parsed = Lyrics.Parse(NetEaseYrc(yrc), "");
            Check(parsed.Cues.Count == 1 && parsed.Cues[0].Line == "I do (it)" && Math.Abs(parsed.Cues[0].At - 11.46) < .001 &&
                  parsed.Cues[0].Marks.Count == 3 && Math.Abs(parsed.Cues[0].Marks[2].Value - 11.85) < .001, "NetEase YRC words");

            string krc = "[ti:x]\n[language:abc]\n[539,2714]<0,313,0>Is <313,279,0>this <592,481,0>real\n";
            parsed = Lyrics.Parse(KrcToLrc(krc), "");
            Check(parsed.Cues.Count == 1 && parsed.Cues[0].Line == "Is this real" && Math.Abs(parsed.Cues[0].Marks[1].Value - .852) < .001, "KRC relative word offsets");
            Check(DecodeKrc(EncodeKrc(krc)) == krc && DecodeKrc(Encoding.ASCII.GetBytes("plain lrc")) == null, "KRC decryption");
        }
        static void Check(bool condition, string detail) { if (!condition) throw new InvalidOperationException("Word timing check failed: " + detail); }
    }
}
