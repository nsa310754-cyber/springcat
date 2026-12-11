using System;
using System.Collections.Generic;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;

namespace BionicRunnerPC
{
    /// <summary>
    /// 「他の CPU」画面: ARM32 / RISC-V / PowerPC / IBM Z などの Linux を入れて、
    /// その CPU 用の実行ファイルを qemu で動かせるようにする (Linux 側の br-cpu を呼ぶ)。
    /// </summary>
    public sealed class CpuForm : Form
    {
        readonly Label state;
        readonly ListView list;
        readonly TextBox log;
        readonly List<Button> needSel = new List<Button>();
        volatile bool busy;

        sealed class Cpu { public string Name = "", Status = "", Desc = ""; }

        public CpuForm()
        {
            Text = "他の CPU — " + Installer.AppName;
            Size = new Size(720, 560);
            MinimumSize = new Size(560, 420);
            StartPosition = FormStartPosition.CenterParent;
            Font = SystemFonts.MessageBoxFont;
            try
            {
                using (var s = typeof(CpuForm).Assembly.GetManifestResourceStream("app.ico")) if (s != null) Icon = new Icon(s);
            }
            catch (Exception) { }

            state = new Label
            {
                Dock = DockStyle.Top, Height = 46, Padding = new Padding(10, 6, 10, 6),
                TextAlign = ContentAlignment.MiddleLeft,
                Text = "この PC と違う CPU 用の Linux プログラムも、ここで CPU を入れておけば動きます (qemu で変換)。",
            };

            var bar = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, Padding = new Padding(6, 2, 6, 4) };
            Btn(bar, "入れる", true, (s, e) => WithSel(c => Add(c, false)));
            Btn(bar, "入れる + 画面・音のライブラリ", true, (s, e) => WithSel(c => Add(c, true)));
            Btn(bar, "消す", true, (s, e) => WithSel(c =>
            {
                if (MessageBox.Show(this, c.Name + " 用の Linux を消します。よろしいですか?", Text,
                                    MessageBoxButtons.OKCancel, MessageBoxIcon.Warning) == DialogResult.OK)
                    Work("remove " + c.Name, "消しています: " + c.Name);
            }));
            Btn(bar, "更新", false, (s, e) => Reload());

            list = new ListView
            {
                Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, MultiSelect = false,
                HideSelection = false, Font = SystemFonts.MessageBoxFont,
            };
            list.Columns.Add("CPU", 110);
            list.Columns.Add("状態", 100);
            list.Columns.Add("説明", 430);
            list.SelectedIndexChanged += (s, e) => UpdateButtons();
            list.DoubleClick += (s, e) => WithSel(c => { if (c.Status == "未") Add(c, false); });

            log = new TextBox
            {
                Dock = DockStyle.Bottom, Height = 150, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
                BackColor = Color.Black, ForeColor = Color.FromArgb(0xE5, 0xE7, 0xEB),
                Font = new Font(FontFamily.GenericMonospace, 9f),
            };

            Controls.Add(list);
            Controls.Add(log);
            Controls.Add(bar);
            Controls.Add(state);
            Shown += (s, e) => Reload();
        }

        Button Btn(FlowLayoutPanel bar, string text, bool needsSelection, EventHandler click)
        {
            var b = new Button { Text = text, AutoSize = true, Margin = new Padding(2) };
            b.Click += click;
            bar.Controls.Add(b);
            if (needsSelection) needSel.Add(b);
            return b;
        }

        void Log(string s)
        {
            if (s != null && s.StartsWith("@@", StringComparison.Ordinal)) return; // 画面用の目印は隠す
            if (InvokeRequired) { BeginInvoke(new Action(() => Log(s))); return; }
            log.AppendText(s + Environment.NewLine);
        }

        Cpu Selected
        {
            get { return list.SelectedItems.Count > 0 ? (Cpu)list.SelectedItems[0].Tag : null; }
        }

        void WithSel(Action<Cpu> act)
        {
            var c = Selected;
            if (c == null) { Log("CPU を選んでください"); return; }
            if (c.Status == "本体") { Log(c.Name + " はこの PC 本体の CPU です (何も入れなくても動きます)"); return; }
            act(c);
        }

        void UpdateButtons()
        {
            var c = Selected;
            foreach (var b in needSel) b.Enabled = !busy && c != null && c.Status != "本体";
        }

        void Add(Cpu c, bool gui)
        {
            if (c.Status == "済" && !gui)
            {
                Log(c.Name + " は既に入っています");
                return;
            }
            Work("add " + c.Name + (gui ? " --gui" : ""),
                 (gui ? "入れています (画面・音のライブラリ込み・数分かかります): " : "入れています: ") + c.Name);
        }

        /// <summary>br-cpu を実行して、その出力を下の欄に流す</summary>
        void Work(string brCpuArgs, string statusText)
        {
            if (busy) return;
            busy = true;
            state.Text = statusText;
            UpdateButtons();
            ThreadPool.QueueUserWorkItem(_ =>
            {
                try
                {
                    Wsl.Exec("/usr/local/bin/br-cpu " + brCpuArgs, null, Log, 3600000);
                }
                catch (Exception e)
                {
                    Log("失敗しました: " + e.Message);
                }
                BeginInvoke(new Action(() =>
                {
                    busy = false;
                    Reload();
                }));
            });
        }

        void Reload()
        {
            if (busy) return;
            ThreadPool.QueueUserWorkItem(_ =>
            {
                var rows = new List<Cpu>();
                string output = Wsl.Exec("/usr/local/bin/br-cpu list", null, null, 60000).Output;
                foreach (var raw in (output ?? "").Split('\n'))
                {
                    string line = raw.TrimEnd('\r');
                    var parts = line.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
                    if (parts.Length < 2) continue;
                    if (parts[0] == "CPU" || parts[0].StartsWith("@@")) continue;
                    var c = new Cpu { Name = parts[0], Status = parts[1] };
                    int idx = line.IndexOf(parts[1], parts[0].Length, StringComparison.Ordinal);
                    c.Desc = idx >= 0 ? line.Substring(idx + parts[1].Length).Trim() : "";
                    rows.Add(c);
                }
                BeginInvoke(new Action(() =>
                {
                    list.BeginUpdate();
                    list.Items.Clear();
                    foreach (var c in rows)
                    {
                        string st = c.Status == "済" ? "入っています" : c.Status == "本体" ? "本体の CPU" : "未導入";
                        var item = new ListViewItem(new[] { c.Name, st, c.Desc }) { Tag = c };
                        if (c.Status == "済") item.ForeColor = Color.DarkGreen;
                        else if (c.Status == "本体") item.ForeColor = Color.Gray;
                        list.Items.Add(item);
                    }
                    list.EndUpdate();
                    UpdateButtons();
                    if (rows.Count == 0)
                        state.Text = "一覧を取得できませんでした。先に Linux のセットアップを済ませてください。";
                }));
            });
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            if (busy && MessageBox.Show(this, "作業中です。閉じますか?", Text,
                    MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes)
            {
                e.Cancel = true;
                return;
            }
            base.OnFormClosing(e);
        }
    }
}
