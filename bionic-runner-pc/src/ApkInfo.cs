using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;

namespace BionicRunnerPC
{
    /// <summary>
    /// APK の中身を読む。APK は ZIP で、主な中身は次のとおり:
    ///   AndroidManifest.xml … アプリの設定書 (バイナリ XML = AXML)。パッケージ名・版・起動画面・権限など
    ///   resources.arsc      … 部品の表。@string/app_name や @mipmap/ic_launcher のような番号 (0x7f……) を、
    ///                          言語・画面密度ごとの実際の値 (文字列やファイルのパス) に引き当てる
    ///   classes*.dex        … アプリ本体のプログラム (Android の仮想マシン ART 用)
    ///   res/ …              … 画像や画面の部品 (XML はこれもバイナリ XML)
    ///   lib/&lt;ABI&gt;/*.so      … CPU 別のネイティブのプログラム (bionic 用 ELF)
    ///   assets/ …           … アプリが自由に使うファイル
    ///   META-INF/ …         … v1 署名。v2 / v3 署名は ZIP の中央ディレクトリの直前の「APK Signing Block」にある
    /// ここでは外部の道具 (aapt など) を使わずに、これらを自前で読み解く。
    /// </summary>
    public sealed class ApkInfo
    {
        public string Package = "";
        public string VersionName = "";
        public long VersionCode;
        public int MinSdk;
        public int TargetSdk;
        public string Label = "";
        public string LauncherActivity;   // 起動画面 (完全なクラス名)
        public string IconPath;           // APK 内のアイコン画像のパス
        public byte[] IconPng;            // 合成済みのアイコン (PNG)。取れなければ null
        public readonly List<string> Permissions = new List<string>();
        public readonly SortedSet<string> Abis = new SortedSet<string>();
        public int DexCount;
        public int FileCount;
        public long UncompressedSize;
        public bool SplitRequired;        // 分割 APK (これ単体では入らない)
        public string SplitName;          // これ自体が分割 APK の一部ならその名前
        public readonly List<string> Signatures = new List<string>();

        // Android の属性の番号 (難読化で属性名が消えていても番号で分かる)
        const int ATTR_NAME = 0x01010003, ATTR_LABEL = 0x01010001, ATTR_ICON = 0x01010002,
                  ATTR_ROUND_ICON = 0x0101052c, ATTR_VERSION_CODE = 0x0101021b, ATTR_VERSION_NAME = 0x0101021c,
                  ATTR_MIN_SDK = 0x0101020c, ATTR_TARGET_SDK = 0x01010270, ATTR_TARGET_ACTIVITY = 0x01010202,
                  ATTR_DRAWABLE = 0x01010199, ATTR_ENABLED = 0x0101000e;

        public static ApkInfo Read(string path)
        {
            using (var fs = File.OpenRead(path))
            {
                var info = new ApkInfo();
                using (var zip = new ZipArchive(fs, ZipArchiveMode.Read, true))
                    info.ReadZip(zip);
                fs.Seek(0, SeekOrigin.Begin);
                info.ReadSigningBlock(fs);
                return info;
            }
        }

        void ReadZip(ZipArchive zip)
        {
            var entries = new Dictionary<string, ZipArchiveEntry>();
            foreach (var e in zip.Entries)
            {
                entries[e.FullName] = e;
                FileCount++;
                UncompressedSize += e.Length;
                string n = e.FullName;
                if (n.StartsWith("classes", StringComparison.Ordinal) && n.EndsWith(".dex", StringComparison.Ordinal) && n.IndexOf('/') < 0)
                    DexCount++;
                if (n.StartsWith("lib/", StringComparison.Ordinal))
                {
                    var parts = n.Split('/');
                    if (parts.Length >= 3 && parts[2].Length > 0) Abis.Add(parts[1]);
                }
                if (n.StartsWith("META-INF/", StringComparison.Ordinal)
                    && (n.EndsWith(".RSA", StringComparison.OrdinalIgnoreCase) || n.EndsWith(".DSA", StringComparison.OrdinalIgnoreCase)
                        || n.EndsWith(".EC", StringComparison.OrdinalIgnoreCase)))
                    if (!Signatures.Contains("v1 (JAR)")) Signatures.Add("v1 (JAR)");
            }

            ZipArchiveEntry manifestEntry;
            if (!entries.TryGetValue("AndroidManifest.xml", out manifestEntry))
                throw new InvalidDataException("AndroidManifest.xml がありません (APK ではありません)");
            var manifest = Axml.Parse(ReadAll(manifestEntry));

            ResTable table = null;
            ZipArchiveEntry arsc;
            if (entries.TryGetValue("resources.arsc", out arsc))
            {
                try { table = ResTable.Parse(ReadAll(arsc)); } catch (Exception) { table = null; }
            }

            int labelRef = 0, iconRef = 0, roundRef = 0;
            string labelText = null;
            foreach (var el in manifest.Elements)
            {
                switch (el.Name)
                {
                    case "manifest":
                        Package = el.Str("package") ?? "";
                        VersionCode = el.Int(ATTR_VERSION_CODE, "versionCode");
                        VersionName = el.Str(ATTR_VERSION_NAME, "versionName") ?? "";
                        SplitName = el.Str("split");
                        if (SplitName != null && SplitName.Length == 0) SplitName = null;
                        break;
                    case "uses-sdk":
                        MinSdk = (int)el.Int(ATTR_MIN_SDK, "minSdkVersion");
                        TargetSdk = (int)el.Int(ATTR_TARGET_SDK, "targetSdkVersion");
                        break;
                    case "uses-permission":
                    case "uses-permission-sdk-23":
                        var perm = el.Str(ATTR_NAME, "name");
                        if (perm != null && !Permissions.Contains(perm)) Permissions.Add(perm);
                        break;
                    case "application":
                        var lab = el.Attr(ATTR_LABEL, "label");
                        if (lab != null) { if (lab.IsReference) labelRef = lab.Data; else labelText = lab.Text; }
                        var ic = el.Attr(ATTR_ICON, "icon");
                        if (ic != null && ic.IsReference) iconRef = ic.Data;
                        var ri = el.Attr(ATTR_ROUND_ICON, "roundIcon");
                        if (ri != null && ri.IsReference) roundRef = ri.Data;
                        break;
                    case "meta-data":
                        if (el.Str(ATTR_NAME, "name") == "com.android.vending.splits.required"
                            && el.Attr(-1, "value") != null && el.Attr(-1, "value").Data != 0)
                            SplitRequired = true;
                        break;
                }
                if (el.Name == "manifest" && el.Attr(-1, "isSplitRequired") != null && el.Attr(-1, "isSplitRequired").Data != 0)
                    SplitRequired = true;
                if (el.Name == "application" && el.Attr(-1, "isSplitRequired") != null && el.Attr(-1, "isSplitRequired").Data != 0)
                    SplitRequired = true;
            }
            LauncherActivity = FindLauncher(manifest);

            if (labelText != null) Label = labelText;
            else if (labelRef != 0 && table != null) Label = table.ResolveString(labelRef) ?? "";
            if (Label.Length == 0) Label = Package;

            if (table != null && (iconRef != 0 || roundRef != 0))
            {
                try { IconPng = BuildIcon(entries, table, iconRef != 0 ? iconRef : roundRef); }
                catch (Exception) { IconPng = null; }
            }
            if (IconPng == null) IconPng = GuessIcon(entries);
        }

        /// <summary>intent-filter に MAIN と LAUNCHER がある activity (または activity-alias) を探す</summary>
        string FindLauncher(Axml doc)
        {
            string current = null;
            bool main = false, launcher = false;
            bool currentEnabled = true;
            foreach (var el in doc.Elements)
            {
                if (el.Name == "activity" || el.Name == "activity-alias")
                {
                    current = el.Str(ATTR_NAME, "name");
                    var en = el.Attr(ATTR_ENABLED, "enabled");
                    currentEnabled = en == null || en.Data != 0;
                    main = launcher = false;
                }
                else if (el.Name == "intent-filter")
                {
                    main = launcher = false;
                }
                else if (el.Name == "action" && el.Str(ATTR_NAME, "name") == "android.intent.action.MAIN") main = true;
                else if (el.Name == "category" && el.Str(ATTR_NAME, "name") == "android.intent.category.LAUNCHER") launcher = true;

                if (main && launcher && current != null && currentEnabled)
                {
                    // activity-alias は名前そのもので起動できる (別名ごとにアイコンが違うことがあるため)
                    string name = current;
                    if (name.StartsWith(".", StringComparison.Ordinal)) name = Package + name;
                    else if (name.IndexOf('.') < 0) name = Package + "." + name;
                    return name;
                }
            }
            return null;
        }

        // ------------------------------------------------------------- アイコン

        byte[] BuildIcon(Dictionary<string, ZipArchiveEntry> entries, ResTable table, int iconRef)
        {
            var paths = table.ResolveFiles(iconRef);
            // ビットマップ (png / webp / jpg) で一番細かいもの
            var bitmap = paths.Where(p => IsBitmap(p.Value) && entries.ContainsKey(p.Value))
                              .OrderByDescending(p => DensityRank(p.Key)).Select(p => p.Value).FirstOrDefault();
            // アダプティブアイコン (Android 8 以降): 背景と前景の 2 枚重ね
            var xml = paths.Where(p => p.Value.EndsWith(".xml", StringComparison.Ordinal) && entries.ContainsKey(p.Value))
                           .OrderByDescending(p => DensityRank(p.Key)).Select(p => p.Value).FirstOrDefault();
            if (xml != null)
            {
                var adaptive = Axml.Parse(ReadAll(entries[xml]));
                Color? bgColor = null;
                string bgPath = null, fgPath = null;
                string inside = null;
                foreach (var el in adaptive.Elements)
                {
                    if (el.Name == "background" || el.Name == "foreground") inside = el.Name;
                    var d = el.Attr(ATTR_DRAWABLE, "drawable");
                    if (d == null || inside == null) continue;
                    if (d.IsReference)
                    {
                        var color = table.ResolveColor(d.Data);
                        if (color.HasValue) { if (inside == "background") bgColor = color; continue; }
                        var files = table.ResolveFiles(d.Data);
                        string best = files.Where(f => IsBitmap(f.Value) && entries.ContainsKey(f.Value))
                                           .OrderByDescending(f => DensityRank(f.Key)).Select(f => f.Value).FirstOrDefault();
                        if (inside == "background") bgPath = best; else fgPath = best;
                    }
                    else if (d.IsColor && inside == "background") bgColor = Color.FromArgb(d.Data);
                }
                if (fgPath != null && CanDecode(fgPath))
                {
                    IconPath = fgPath;
                    return ComposeAdaptive(bgColor, bgPath != null && CanDecode(bgPath) ? ReadAll(entries[bgPath]) : null,
                                           ReadAll(entries[fgPath]));
                }
            }
            if (bitmap != null && CanDecode(bitmap))
            {
                IconPath = bitmap;
                return ToPng(ReadAll(entries[bitmap]));
            }
            return null;
        }

        /// <summary>アイコンの番号から引けない (ベクター画像だけ等) ときは、それらしい画像を探す</summary>
        byte[] GuessIcon(Dictionary<string, ZipArchiveEntry> entries)
        {
            var cands = entries.Keys.Where(k => k.StartsWith("res/", StringComparison.Ordinal) && CanDecode(k)
                                                && (k.Contains("ic_launcher") || k.Contains("app_icon") || k.Contains("icon")))
                               .OrderByDescending(k => k.Contains("ic_launcher.") || k.Contains("ic_launcher_round.") ? 1 : 0)
                               .ThenByDescending(k => entries[k].Length).ToList();
            foreach (var c in cands)
            {
                try { IconPath = c; return ToPng(ReadAll(entries[c])); } catch (Exception) { }
            }
            return null;
        }

        static bool IsBitmap(string p)
        {
            return p.EndsWith(".png", StringComparison.OrdinalIgnoreCase) || p.EndsWith(".webp", StringComparison.OrdinalIgnoreCase)
                || p.EndsWith(".jpg", StringComparison.OrdinalIgnoreCase);
        }

        /// <summary>System.Drawing で読める形式か (webp は Windows の標準機能では読めないことがある)</summary>
        static bool CanDecode(string p)
        {
            return (p.EndsWith(".png", StringComparison.OrdinalIgnoreCase) && !p.EndsWith(".9.png", StringComparison.OrdinalIgnoreCase))
                || p.EndsWith(".jpg", StringComparison.OrdinalIgnoreCase);
        }

        static int DensityRank(int density)
        {
            if (density == 0xFFFF) return 1000;     // anydpi
            if (density == 0xFFFE) return -1;       // nodpi
            return density == 0 ? 160 : density;   // 0 = 指定なし (mdpi 扱い)
        }

        static byte[] ToPng(byte[] data)
        {
            using (var ms = new MemoryStream(data))
            using (var img = Image.FromStream(ms))
            using (var bmp = new Bitmap(256, 256))
            {
                using (var g = Graphics.FromImage(bmp))
                {
                    g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    g.DrawImage(img, new Rectangle(0, 0, 256, 256));
                }
                return SavePng(bmp);
            }
        }

        /// <summary>背景と前景を重ね、角の丸い四角に切り抜く (前景は 108dp のうち中央 72dp が見える範囲)</summary>
        static byte[] ComposeAdaptive(Color? bg, byte[] bgImage, byte[] fg)
        {
            const int S = 256;
            using (var bmp = new Bitmap(S, S))
            {
                using (var g = Graphics.FromImage(bmp))
                {
                    g.SmoothingMode = SmoothingMode.AntiAlias;
                    g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    using (var path = RoundRect(new Rectangle(0, 0, S - 1, S - 1), S / 5))
                    {
                        g.SetClip(path);
                        g.Clear(bg ?? Color.White);
                        var full = new Rectangle(-S / 4, -S / 4, S * 3 / 2, S * 3 / 2); // 108dp を 72dp の枠に合わせる
                        if (bgImage != null)
                            using (var ms = new MemoryStream(bgImage)) using (var img = Image.FromStream(ms)) g.DrawImage(img, full);
                        using (var ms = new MemoryStream(fg)) using (var img = Image.FromStream(ms)) g.DrawImage(img, full);
                    }
                }
                return SavePng(bmp);
            }
        }

        static GraphicsPath RoundRect(Rectangle r, int radius)
        {
            var p = new GraphicsPath();
            int d = radius * 2;
            p.AddArc(r.X, r.Y, d, d, 180, 90);
            p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
            p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
            p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
            p.CloseFigure();
            return p;
        }

        static byte[] SavePng(Bitmap bmp)
        {
            using (var ms = new MemoryStream())
            {
                bmp.Save(ms, System.Drawing.Imaging.ImageFormat.Png);
                return ms.ToArray();
            }
        }

        /// <summary>PNG を Windows のアイコン (.ico) にする (Windows Vista 以降は PNG 入りの ico を読める)</summary>
        public static void SaveIco(byte[] png, string path)
        {
            using (var f = File.Create(path))
            using (var w = new BinaryWriter(f))
            {
                w.Write((short)0); w.Write((short)1); w.Write((short)1);       // ICONDIR: 1 枚
                w.Write((byte)0); w.Write((byte)0);                            // 幅・高さ 256 は 0 と書く
                w.Write((byte)0); w.Write((byte)0);
                w.Write((short)1); w.Write((short)32);
                w.Write(png.Length); w.Write(6 + 16);
                w.Write(png);
            }
        }

        static byte[] ReadAll(ZipArchiveEntry e)
        {
            using (var s = e.Open())
            using (var m = new MemoryStream())
            {
                s.CopyTo(m);
                return m.ToArray();
            }
        }

        // ---------------------------------------------------------------- 署名

        /// <summary>ZIP の中央ディレクトリの直前にある「APK Signing Block」(v2 / v3 署名) を探す</summary>
        void ReadSigningBlock(Stream s)
        {
            long len = s.Length;
            int tail = (int)Math.Min(len, 65536 + 22);
            var buf = new byte[tail];
            s.Seek(len - tail, SeekOrigin.Begin);
            ReadFully(s, buf);
            int eocd = -1;
            for (int i = tail - 22; i >= 0; i--)
                if (buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 5 && buf[i + 3] == 6) { eocd = i; break; }
            if (eocd < 0) return;
            long cdOffset = BitConverter.ToUInt32(buf, eocd + 16);
            if (cdOffset < 32) return;
            var footer = new byte[24];
            s.Seek(cdOffset - 24, SeekOrigin.Begin);
            ReadFully(s, footer);
            if (Encoding.ASCII.GetString(footer, 8, 16) != "APK Sig Block 42") return;
            long blockSize = BitConverter.ToInt64(footer, 0);
            if (blockSize < 24 || blockSize > cdOffset) return;
            var block = new byte[blockSize - 24];
            s.Seek(cdOffset - blockSize, SeekOrigin.Begin);
            ReadFully(s, block);
            int pos = 0;
            while (pos + 12 <= block.Length)
            {
                long pairLen = BitConverter.ToInt64(block, pos);
                if (pairLen < 4 || pos + 8 + pairLen > block.Length) break;
                uint id = BitConverter.ToUInt32(block, pos + 8);
                string name = id == 0x7109871a ? "v2" : id == 0xf05368c0 ? "v3" : id == 0x1b93ad61 ? "v3.1" : null;
                if (name != null && !Signatures.Contains(name)) Signatures.Add(name);
                pos += 8 + (int)pairLen;
            }
        }

        static void ReadFully(Stream s, byte[] b)
        {
            int got = 0;
            while (got < b.Length)
            {
                int n = s.Read(b, got, b.Length - got);
                if (n <= 0) break;
                got += n;
            }
        }

        /// <summary>画面に出す説明</summary>
        public string Describe()
        {
            var sb = new StringBuilder();
            sb.Append("アプリ名: ").Append(Label).Append('\n');
            sb.Append("パッケージ: ").Append(Package).Append('\n');
            sb.Append("版: ").Append(VersionName).Append(" (").Append(VersionCode).Append(")\n");
            sb.Append("対応 Android: ").Append(SdkName(MinSdk)).Append(" 以降 (目標 ").Append(SdkName(TargetSdk)).Append(")\n");
            sb.Append("起動画面: ").Append(LauncherActivity ?? "なし (ホームに出ないアプリ)").Append('\n');
            sb.Append("ネイティブ (CPU): ").Append(Abis.Count == 0 ? "なし (Java / Kotlin のみ・どの CPU でも動く)" : string.Join(", ", Abis)).Append('\n');
            sb.Append("プログラム (dex): ").Append(DexCount).Append(" 個 / ファイル ").Append(FileCount).Append(" 個 ")
              .Append(UncompressedSize >> 20).Append(" MB\n");
            sb.Append("署名: ").Append(Signatures.Count == 0 ? "なし (このままでは入りません)" : string.Join(" + ", Signatures)).Append('\n');
            sb.Append("権限: ").Append(Permissions.Count).Append(" 個");
            if (Permissions.Count > 0)
                sb.Append(" (").Append(string.Join(", ", Permissions.Take(6).Select(p => p.Substring(p.LastIndexOf('.') + 1))))
                  .Append(Permissions.Count > 6 ? " …" : "").Append(')');
            if (SplitName != null) sb.Append("\n※ 分割 APK の一部 (").Append(SplitName).Append(") です。本体の APK と一緒に入れる必要があります。");
            else if (SplitRequired) sb.Append("\n※ 分割 APK が必要なアプリです (.apks / .xapk の形でまとめて入れてください)。");
            return sb.ToString();
        }

        static string SdkName(int sdk)
        {
            string[] names = { "", "1.0", "1.1", "1.5", "1.6", "2.0", "2.0.1", "2.1", "2.2", "2.3", "2.3.3", "3.0", "3.1", "3.2",
                               "4.0", "4.0.3", "4.1", "4.2", "4.3", "4.4", "4.4W", "5.0", "5.1", "6", "7.0", "7.1", "8.0", "8.1",
                               "9", "10", "11", "12", "12L", "13", "14", "15", "16" };
            if (sdk <= 0) return "?";
            return (sdk < names.Length ? "Android " + names[sdk] : "Android") + " (API " + sdk + ")";
        }

        // =====================================================================
        //  バイナリ XML (AXML) — AndroidManifest.xml や res/ の XML の形式
        // =====================================================================

        public sealed class Value
        {
            public int Type;     // Res_value の dataType
            public int Data;
            public string Text;  // 文字列のとき
            public bool IsReference { get { return Type == 0x01 && Data != 0; } }
            public bool IsColor { get { return Type >= 0x1c && Type <= 0x1f; } }
        }

        public sealed class Element
        {
            public string Name;
            public readonly List<KeyValuePair<string, Value>> Attrs = new List<KeyValuePair<string, Value>>();
            public readonly List<int> AttrIds = new List<int>();

            /// <summary>属性を番号 (android:… の資源番号) か名前で探す</summary>
            public Value Attr(int resId, string name)
            {
                for (int i = 0; i < Attrs.Count; i++)
                    if ((resId > 0 && AttrIds[i] == resId) || Attrs[i].Key == name) return Attrs[i].Value;
                return null;
            }

            public string Str(string name) { var v = Attr(-1, name); return v == null ? null : v.Text ?? (v.Type != 0 ? v.Data.ToString() : null); }
            public string Str(int id, string name) { var v = Attr(id, name); return v == null ? null : v.Text ?? (v.Type != 0 ? v.Data.ToString() : null); }

            public long Int(int id, string name)
            {
                var v = Attr(id, name);
                if (v == null) return 0;
                if (v.Text != null) { long r; return long.TryParse(v.Text, out r) ? r : 0; }
                return (uint)v.Data;
            }
        }

        public sealed class Axml
        {
            public readonly List<Element> Elements = new List<Element>(); // 出てくる順 (入れ子は平らに)

            public static Axml Parse(byte[] b)
            {
                var doc = new Axml();
                if (b.Length < 8 || U16(b, 0) != 0x0003) throw new InvalidDataException("バイナリ XML ではありません");
                int pos = U16(b, 2);
                string[] strings = new string[0];
                int[] resIds = new int[0];
                while (pos + 8 <= b.Length)
                {
                    int type = U16(b, pos), hsize = U16(b, pos + 2), size = I32(b, pos + 4);
                    if (size < 8 || pos + size > b.Length) break;
                    if (type == 0x0001) strings = ReadStringPool(b, pos);
                    else if (type == 0x0180)
                    {
                        int n = (size - hsize) / 4;
                        resIds = new int[n];
                        for (int i = 0; i < n; i++) resIds[i] = I32(b, pos + hsize + i * 4);
                    }
                    else if (type == 0x0102)
                    {
                        var el = new Element();
                        int ext = pos + hsize;
                        el.Name = Str(strings, I32(b, ext + 4));
                        int attrStart = U16(b, ext + 8), attrSize = U16(b, ext + 10), attrCount = U16(b, ext + 12);
                        for (int i = 0; i < attrCount; i++)
                        {
                            int a = ext + attrStart + i * attrSize;
                            int nameIdx = I32(b, a + 4), raw = I32(b, a + 8);
                            var v = new Value { Type = b[a + 15], Data = I32(b, a + 16) };
                            if (v.Type == 0x03) v.Text = Str(strings, v.Data);
                            else if (raw >= 0) v.Text = Str(strings, raw);
                            el.Attrs.Add(new KeyValuePair<string, Value>(Str(strings, nameIdx), v));
                            el.AttrIds.Add(nameIdx >= 0 && nameIdx < resIds.Length ? resIds[nameIdx] : 0);
                        }
                        doc.Elements.Add(el);
                    }
                    pos += size;
                }
                return doc;
            }

            static string Str(string[] pool, int i)
            {
                return i >= 0 && i < pool.Length ? pool[i] : null;
            }
        }

        /// <summary>文字列プール (UTF-8 か UTF-16) を読む。AXML と resources.arsc で共通</summary>
        static string[] ReadStringPool(byte[] b, int pos)
        {
            int count = I32(b, pos + 8);
            int flags = I32(b, pos + 16);
            int stringsStart = I32(b, pos + 20);
            bool utf8 = (flags & 0x100) != 0;
            int hsize = U16(b, pos + 2);
            var result = new string[count];
            for (int i = 0; i < count; i++)
            {
                int off = pos + stringsStart + I32(b, pos + hsize + i * 4);
                try
                {
                    if (utf8)
                    {
                        int p = off;
                        if ((b[p] & 0x80) != 0) p += 2; else p += 1;          // UTF-16 での長さ (使わない)
                        int len = b[p];
                        if ((len & 0x80) != 0) { len = ((len & 0x7f) << 8) | b[p + 1]; p += 2; } else p += 1;
                        result[i] = Encoding.UTF8.GetString(b, p, len);
                    }
                    else
                    {
                        int p = off;
                        int len = U16(b, p);
                        if ((len & 0x8000) != 0) { len = ((len & 0x7fff) << 16) | U16(b, p + 2); p += 4; } else p += 2;
                        result[i] = Encoding.Unicode.GetString(b, p, len * 2);
                    }
                }
                catch (Exception)
                {
                    result[i] = "";
                }
            }
            return result;
        }

        // =====================================================================
        //  resources.arsc — 資源番号 0xPPTTEEEE (パッケージ・種類・項目) を値に引き当てる表
        // =====================================================================

        sealed class ResTable
        {
            string[] values = new string[0];
            /// <summary>(パッケージ, 種類, 項目) → 設定 (言語・密度) ごとの値</summary>
            readonly Dictionary<int, List<Entry>> map = new Dictionary<int, List<Entry>>();

            sealed class Entry
            {
                public string Language;
                public int Density;
                public int Type;
                public int Data;
            }

            public static ResTable Parse(byte[] b)
            {
                var t = new ResTable();
                if (U16(b, 0) != 0x0002) throw new InvalidDataException("resources.arsc ではありません");
                int pos = U16(b, 2);
                while (pos + 8 <= b.Length)
                {
                    int type = U16(b, pos), size = I32(b, pos + 4);
                    if (size < 8 || pos + size > b.Length) break;
                    if (type == 0x0001) t.values = ReadStringPool(b, pos);
                    else if (type == 0x0200) t.ReadPackage(b, pos, size);
                    pos += size;
                }
                return t;
            }

            void ReadPackage(byte[] b, int start, int size)
            {
                int pkgId = I32(b, start + 8);
                int pos = start + U16(b, start + 2);
                int end = start + size;
                while (pos + 8 <= end)
                {
                    int type = U16(b, pos), hsize = U16(b, pos + 2), csize = I32(b, pos + 4);
                    if (csize < 8 || pos + csize > end) break;
                    if (type == 0x0201) ReadType(b, pos, hsize, pkgId);
                    pos += csize;
                }
            }

            void ReadType(byte[] b, int pos, int hsize, int pkgId)
            {
                int typeId = b[pos + 8];
                int flags = b[pos + 9];
                int entryCount = I32(b, pos + 12);
                int entriesStart = I32(b, pos + 16);
                int cfg = pos + 20;
                int cfgSize = I32(b, cfg);
                string lang = "";
                if (cfgSize >= 12 && b[cfg + 8] != 0)
                {
                    lang = (b[cfg + 8] & 0x80) != 0 ? "?" : Encoding.ASCII.GetString(b, cfg + 8, 2);
                }
                int density = cfgSize >= 16 ? U16(b, cfg + 14) : 0;
                bool sparse = (flags & 0x01) != 0, offset16 = (flags & 0x02) != 0;
                int idx = pos + hsize;
                for (int i = 0; i < entryCount; i++)
                {
                    int entryIndex, off;
                    if (sparse)
                    {
                        entryIndex = U16(b, idx + i * 4);
                        off = U16(b, idx + i * 4 + 2) * 4;
                    }
                    else if (offset16)
                    {
                        entryIndex = i;
                        int o = U16(b, idx + i * 2);
                        if (o == 0xFFFF) continue;
                        off = o * 4;
                    }
                    else
                    {
                        entryIndex = i;
                        off = I32(b, idx + i * 4);
                        if (off == -1) continue;
                    }
                    int e = pos + entriesStart + off;
                    if (e + 8 > b.Length) continue;
                    int eflags = U16(b, e + 2);
                    var entry = new Entry { Language = lang, Density = density };
                    if ((eflags & 0x0008) != 0)
                    {
                        // コンパクトな項目: 値の種類はフラグの上位 8 bit、値はすぐ後ろ
                        entry.Type = eflags >> 8;
                        entry.Data = I32(b, e + 4);
                    }
                    else if ((eflags & 0x0001) != 0)
                    {
                        continue; // 複合 (スタイル等) は使わない
                    }
                    else
                    {
                        int esize = U16(b, e);
                        int v = e + esize;
                        if (v + 8 > b.Length) continue;
                        entry.Type = b[v + 3];
                        entry.Data = I32(b, v + 4);
                    }
                    int id = (pkgId << 24) | (typeId << 16) | entryIndex;
                    List<Entry> list;
                    if (!map.TryGetValue(id, out list)) map[id] = list = new List<Entry>();
                    list.Add(entry);
                }
            }

            IEnumerable<Entry> Follow(int id, int depth = 0)
            {
                List<Entry> list;
                if (depth > 8 || !map.TryGetValue(id, out list)) yield break;
                foreach (var e in list)
                {
                    if (e.Type == 0x01 && e.Data != 0)
                    {
                        foreach (var x in Follow(e.Data, depth + 1))
                            yield return new Entry { Language = e.Language.Length > 0 ? e.Language : x.Language,
                                                     Density = e.Density != 0 ? e.Density : x.Density, Type = x.Type, Data = x.Data };
                    }
                    else yield return e;
                }
            }

            /// <summary>文字列 (アプリ名など)。日本語があれば日本語、なければ既定の言語</summary>
            public string ResolveString(int id)
            {
                var all = Follow(id).Where(e => e.Type == 0x03 && e.Data >= 0 && e.Data < values.Length).ToList();
                var pick = all.FirstOrDefault(e => e.Language == "ja") ?? all.FirstOrDefault(e => e.Language == "")
                        ?? all.FirstOrDefault(e => e.Language == "en") ?? all.FirstOrDefault();
                return pick == null ? null : values[pick.Data];
            }

            /// <summary>ファイルのパス (密度 → パス)</summary>
            public List<KeyValuePair<int, string>> ResolveFiles(int id)
            {
                return Follow(id).Where(e => e.Type == 0x03 && e.Data >= 0 && e.Data < values.Length)
                                 .Select(e => new KeyValuePair<int, string>(e.Density, values[e.Data])).ToList();
            }

            public Color? ResolveColor(int id)
            {
                var c = Follow(id).FirstOrDefault(e => e.Type >= 0x1c && e.Type <= 0x1f);
                if (c == null) return null;
                return Color.FromArgb(c.Type == 0x1d || c.Type == 0x1f ? (c.Data | unchecked((int)0xFF000000)) : c.Data);
            }
        }

        static int U16(byte[] b, int o) { return b[o] | (b[o + 1] << 8); }
        static int I32(byte[] b, int o) { return b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24); }
    }
}
