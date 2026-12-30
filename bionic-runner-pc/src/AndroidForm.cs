using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Threading;
using System.Windows.Forms;

namespace BionicRunnerPC
{
    /// <summary>Android の管理画面: 準備・起動・停止・APK のインストール・入れたアプリの一覧</summary>
    public sealed class AndroidForm : Form
    {
        readonly Label state;
        readonly ListView apps;
        readonly TextBox log;
        readonly ImageList icons = new ImageList { ImageSize = new Size(48, 48), ColorDepth = ColorDepth.Depth32Bit };
        readonly List<Button> needReady = new List<Button>();
        Button setupButton, removeButton;
        volatile bool busy;

        public AndroidForm()
        {
            Text = "Android アプリ — " + Installer.AppName;
            Size = new Size(760, 600);
            MinimumSize = new Size(560, 420);
            StartPosition = FormStartPosition.CenterParent;
            Font = SystemFonts.MessageBoxFont;
            try
            {
                using (var s = typeof(AndroidForm).Assembly.GetManifestResourceStream("app.ico")) if (s != null) Icon = new Icon(s);
            }
            catch (Exception) { }

            state = new Label { Dock = DockStyle.Top, Height = 40, Padding = new Padding(10, 0, 10, 0), TextAlign = ContentAlignment.MiddleLeft };
            var bar = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, Padding = new Padding(6, 2, 6, 4) };
            setupButton = Btn(bar, "Android を準備 (約 3 GB)", false, (s, e) => DoSetup());
            Btn(bar, "APK をインストール…", true, (s, e) => PickApk());
            Btn(bar, "Android を起動", true, (s, e) => Work(l => AndroidVm.EnsureRunning(l)));
            Btn(bar, "停止", true, (s, e) => Work(l => { AndroidVm.Stop(); l("Android を停止しました"); }));
            Btn(bar, "開く", true, (s, e) => WithSelected(a => Work(l => AndroidVm.Launch(a.Package, l))));
            Btn(bar, "アンインストール", true, (s, e) => WithSelected(a =>
            {
                if (MessageBox.Show(this, a.Label + " を Android から削除します (アプリのデータも消えます)。", Text,
                                    MessageBoxButtons.OKCancel, MessageBoxIcon.Warning) == DialogResult.OK)
                    Work(l => AndroidVm.Uninstall(a.Package, l));
            }));
            Btn(bar, "アイコンを作り直す", true, (s, e) => WithSelected(a =>
            {
                Installer.AddAndroidShortcut(a);
                Log("デスクトップとスタートメニューに「" + a.Label + "」を置きました");
            }));
            removeButton = Btn(bar, "Android を削除…", false, (s, e) => RemoveAndroid());

            apps = new ListView
            {
                Dock = DockStyle.Fill, View = View.Tile, LargeImageList = icons, TileSize = new Size(220, 60),
                MultiSelect = false, HideSelection = false,
            };
            apps.DoubleClick += (s, e) => WithSelected(a => Work(l => AndroidVm.Launch(a.Package, l)));
            apps.AllowDrop = true;
            apps.DragEnter += (s, e) => { if (e.Data.GetDataPresent(DataFormats.FileDrop)) e.Effect = DragDropEffects.Copy; };
            apps.DragDrop += (s, e) =>
            {
                var files = e.Data.GetData(DataFormats.FileDrop) as string[];
                if (files != null) foreach (var f in files) InstallFile(f);
            };

            log = new TextBox
            {
                Dock = DockStyle.Bottom, Height = 150, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
                BackColor = Color.Black, ForeColor = Color.FromArgb(0xE5, 0xE7, 0xEB),
                Font = new Font(FontFamily.GenericMonospace, 9f),
            };

            Controls.Add(apps);
            Controls.Add(log);
            Controls.Add(bar);
            Controls.Add(state);
            Shown += (s, e) => Refresh2();
        }

        Button Btn(FlowLayoutPanel bar, string text, bool needsAndroid, EventHandler click)
        {
            var b = new Button { Text = text, AutoSize = true, Margin = new Padding(2) };
            b.Click += click;
            bar.Controls.Add(b);
            if (needsAndroid) needReady.Add(b);
            return b;
        }

        void Log(string s)
        {
            if (InvokeRequired) { BeginInvoke(new Action(() => Log(s))); return; }
            log.AppendText(s + Environment.NewLine);
        }

        void Refresh2()
        {
            bool ready = AndroidVm.IsReady;
            state.Text = ready
                ? "✔ Android: " + AndroidVm.ImageName + "  ·  APK をここにドラッグするか、エクスプローラーで APK をダブルクリックするとインストールできます"
                : "Android はまだ入っていません。「Android を準備」を押してください (Google 公式のエミュレーターと Android 本体をダウンロードします)";
            state.ForeColor = ready ? Color.DarkGreen : Color.DarkOrange;
            foreach (var b in needReady) b.Enabled = ready && !busy;
            setupButton.Enabled = !busy;
            removeButton.Enabled = !busy && (ready || Directory.Exists(AndroidVm.Root));
            setupButton.Text = ready ? "Android を入れ直す" : "Android を準備 (約 3 GB)";

            apps.Items.Clear();
            icons.Images.Clear();
            foreach (var a in AndroidVm.List())
            {
                int img = -1;
                if (a.IconFile != null)
                {
                    try
                    {
                        string png = Path.ChangeExtension(a.IconFile, ".png");
                        using (var im = Image.FromFile(png)) icons.Images.Add(new Bitmap(im, 48, 48));
                        img = icons.Images.Count - 1;
                    }
                    catch (Exception) { }
                }
                var item = new ListViewItem(a.Label, img) { Tag = a };
                item.SubItems.Add(a.Package);
                apps.Items.Add(item);
            }
        }

        void WithSelected(Action<AndroidVm.Installed> act)
        {
            if (apps.SelectedItems.Count == 0) { Log("アプリを選んでください"); return; }
            act((AndroidVm.Installed)apps.SelectedItems[0].Tag);
        }

        void Work(Action<Action<string>> job)
        {
            if (busy) return;
            busy = true;
            Refresh2();
            ThreadPool.QueueUserWorkItem(_ =>
            {
                try { job(Log); }
                catch (Exception e) { Log("失敗しました: " + e.Message); }
                BeginInvoke(new Action(() => { busy = false; Refresh2(); }));
            });
        }

        void DoSetup()
        {
            if (MessageBox.Show(this,
                    "Windows で APK を動かすための Android を入れます。\n\n"
                    + "・Google 公式の Android Emulator と Android 本体 (Google Play 付き) を、Google の配布元からダウンロードします (約 3 GB)\n"
                    + "・展開とアプリのデータ用に、ディスクを合計 15〜25 GB ほど使います\n"
                    + "・CPU の仮想化を使います (必要なら Windows の機能を有効にして再起動します)\n\n始めますか?",
                    Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
            if (busy) return;
            busy = true;
            Refresh2();
            ThreadPool.QueueUserWorkItem(_ =>
            {
                var r = AndroidVm.Setup(Log, msg => (bool)Invoke(new Func<bool>(() =>
                    MessageBox.Show(this, msg, Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes)));
                BeginInvoke(new Action(() =>
                {
                    busy = false;
                    Refresh2();
                    if (r == AndroidVm.Outcome.NeedReboot
                        && MessageBox.Show(this, "PC の再起動が必要です。今すぐ再起動しますか?\n(再起動後、自動で続きから始まります)",
                                           Text, MessageBoxButtons.YesNo) == DialogResult.Yes)
                        Process.Start(new ProcessStartInfo("shutdown.exe", "/r /t 5") { CreateNoWindow = true, UseShellExecute = false });
                    if (r == AndroidVm.Outcome.Done) Work(l => AndroidVm.EnsureRunning(l));
                }));
            });
        }

        /// <summary>Android を丸ごと削除する (「Android を準備」の逆)</summary>
        void RemoveAndroid()
        {
            long bytes = AndroidVm.DiskUsage();
            int count = AndroidVm.List().Count;
            if (MessageBox.Show(this,
                    "Android を丸ごと削除します。\n\n"
                    + "・エミュレーター・Android 本体・仮想の端末\n"
                    + "・入れた Android アプリ " + count + " 個と、そのデータ (ゲームのセーブなども)\n"
                    + "・それらのアイコンと、Windows の「設定 → アプリ」の項目\n\n"
                    + "約 " + (bytes >> 30) + " GB の空きが戻ります。元に戻せません。よろしいですか?\n"
                    + "(また APK を開けば、準備からやり直せます)",
                    Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Warning) != DialogResult.OK) return;
            Work(l => AndroidVm.RemoveAll(l));
        }

        void PickApk()
        {
            using (var d = new OpenFileDialog { Title = "Android アプリ (APK) を選択", Filter = "Android アプリ (*.apk;*.apks;*.xapk;*.apkm)|*.apk;*.apks;*.xapk;*.apkm|すべてのファイル (*.*)|*.*" })
                if (d.ShowDialog(this) == DialogResult.OK) InstallFile(d.FileName);
        }

        public void InstallFile(string path)
        {
            Work(l =>
            {
                var app = AndroidVm.InstallPackage(path, l);
                if (app != null && app.Activity != null) AndroidVm.Launch(app.Package, l);
            });
        }

        /// <summary>RunOnce (再起動後) から呼ばれたとき: そのまま準備の続きを行う</summary>
        public void ContinueSetup()
        {
            Shown += (s, e) => BeginInvoke(new Action(() =>
            {
                if (busy) return;
                busy = true;
                ThreadPool.QueueUserWorkItem(_ =>
                {
                    var r = AndroidVm.Setup(Log, msg => (bool)Invoke(new Func<bool>(() =>
                        MessageBox.Show(this, msg, Text, MessageBoxButtons.YesNo) == DialogResult.Yes)));
                    BeginInvoke(new Action(() => { busy = false; Refresh2(); if (r == AndroidVm.Outcome.Done) Work(l => AndroidVm.EnsureRunning(l)); }));
                });
            }));
        }
    }

    /// <summary>エクスプローラーから APK を開いたとき・アプリのアイコンから開いたときの、小さな進み具合の窓</summary>
    public sealed class TaskWindow : Form
    {
        readonly Label text;
        volatile string last;

        TaskWindow(string title)
        {
            Text = title;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = MinimizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            Font = SystemFonts.MessageBoxFont;
            ClientSize = new Size(480, 130);
            try
            {
                using (var s = typeof(TaskWindow).Assembly.GetManifestResourceStream("app.ico")) if (s != null) Icon = new Icon(s);
            }
            catch (Exception) { }
            text = new Label { Left = 16, Top = 12, Width = 448, Height = 70, Text = "準備しています…" };
            var bar = new ProgressBar { Left = 16, Top = 92, Width = 448, Height = 18, Style = ProgressBarStyle.Marquee };
            Controls.Add(text);
            Controls.Add(bar);
        }

        void Set(string s)
        {
            last = s;
            if (InvokeRequired) { BeginInvoke(new Action(() => Set2(s))); return; }
            Set2(s);
        }

        void Set2(string s)
        {
            // 長い記録は最後の数行だけ窓に出す
            var lines = s.Split('\n');
            text.Text = string.Join("\n", lines, Math.Max(0, lines.Length - 3), Math.Min(3, lines.Length));
        }

        /// <summary>job を別スレッドで動かし、終わるまで窓を出す。job が null 以外を返したら、それをエラーとして表示する</summary>
        public static void Run(string title, Func<Action<string>, string> job)
        {
            using (var w = new TaskWindow(title))
            {
                string error = null;
                w.Shown += (s, e) => ThreadPool.QueueUserWorkItem(_ =>
                {
                    try { error = job(w.Set); }
                    catch (Exception ex) { error = ex.Message; }
                    w.BeginInvoke(new Action(w.Close));
                });
                Application.Run(w);
                // 窓に出ていた最後の知らせ (失敗の理由を含むことが多い) も一緒に見せる
                if (error != null && w.last != null && !error.Contains(w.last)) error += "\n\n" + w.last;
                if (error != null) MessageBox.Show(error, title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }
    }
}
