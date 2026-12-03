using System;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("Bionic Runner PC")]
[assembly: AssemblyDescription("Windows で Linux (glibc) と Android (bionic) の実行ファイルを動かす")]
[assembly: AssemblyProduct("Bionic Runner PC")]
[assembly: AssemblyCompany("springcat")]
[assembly: AssemblyCopyright("springcat")]
[assembly: AssemblyVersion("1.5.1.0")]
[assembly: AssemblyFileVersion("1.5.1.0")]
[assembly: ComVisible(false)]

namespace BionicRunnerPC
{
    static class Program
    {
        [DllImport("user32.dll")]
        static extern bool SetProcessDPIAware();

        [STAThread]
        static void Main(string[] args)
        {
            try { SetProcessDPIAware(); } catch (Exception) { }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            // デスクトップの「Linux (glibc)」「Termux (bionic)」アイコンから: 端末を開いて終わる。
            // 管理者として実行されていれば root (#)、そうでなければ一般ユーザー ($)
            if (args.Length >= 2 && args[0] == "--terminal")
            {
                try
                {
                    Wsl.OpenTerminal(args[1] == "termux");
                }
                catch (Exception e)
                {
                    MessageBox.Show("端末を開けませんでした: " + e.Message, Installer.AppName);
                }
                return;
            }

            // エクスプローラーでダブルクリック / 右クリック →「Linux で実行」から
            if (args.Length >= 2 && args[0] == "--open")
            {
                Launcher.OpenFromExplorer(args[1]);
                return;
            }

            // ---- Android (APK) ----
            // エクスプローラーで APK をダブルクリック → Android に入れて開く
            if (args.Length >= 2 && args[0] == "--install-apk")
            {
                string apk = args[1];
                if (!AndroidVm.IsReady)
                {
                    MessageBox.Show("APK を入れるための Android がまだ準備されていません。\n次の画面で「Android を準備」を押してください。",
                                    Installer.AppName);
                    var f = new AndroidForm();
                    Application.Run(f);
                    return;
                }
                TaskWindow.Run("Android にインストール — " + System.IO.Path.GetFileName(apk), set =>
                {
                    var app = AndroidVm.InstallPackage(apk, set);
                    if (app == null) return "Android を起動できませんでした。";
                    if (app.Activity != null) AndroidVm.Launch(app.Package, set);
                    return null;
                });
                return;
            }
            // スタートメニュー / デスクトップの Android アプリのアイコンから
            if (args.Length >= 2 && args[0] == "--android-launch")
            {
                string pkg = args[1];
                var app = AndroidVm.Find(pkg);
                TaskWindow.Run(app != null ? app.Label : pkg, set => AndroidVm.Launch(pkg, set) ? null : "開けませんでした。");
                return;
            }
            // Windows の「設定 → アプリ」やスタートメニューの「アンインストール」から
            if (args.Length >= 2 && args[0] == "--android-uninstall")
            {
                string pkg = args[1];
                var app = AndroidVm.Find(pkg);
                string label = app != null ? app.Label : pkg;
                if (MessageBox.Show(label + " をアンインストールしますか?\n(Android の中のアプリと、そのデータが消えます)",
                                    label, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) return;
                TaskWindow.Run(label + " のアンインストール", set => AndroidVm.Uninstall(pkg, set) ? null : "アンインストールできませんでした。");
                return;
            }
            if (args.Length >= 1 && args[0] == "--uninstall")
            {
                if (MessageBox.Show(Installer.AppName + " をアンインストールします。\n\n"
                                    + "・Linux 環境 (BionicRunner) とその中のファイル\n・Android とその中のアプリ・データ\n"
                                    + "・アイコン、エクスプローラーへの登録\nをすべて削除します。元に戻せません。よろしいですか?\n"
                                    + "(WSL 本体は Windows に残ります)",
                                    Installer.AppName, MessageBoxButtons.OKCancel, MessageBoxIcon.Warning) != DialogResult.OK) return;
                TaskWindow.Run(Installer.AppName + " のアンインストール", set => { set("削除しています…"); Installer.Uninstall(); return null; });
                MessageBox.Show("アンインストールしました。", Installer.AppName);
                return;
            }
            if (args.Length >= 1 && (args[0] == "--android" || args[0] == "--continue-android"))
            {
                var f = new AndroidForm();
                if (args[0] == "--continue-android") f.ContinueSetup();
                Application.Run(f);
                return;
            }

            // 古い版の exe を開いたが、もっと新しい版が入っている: そちらを開く
            try
            {
                var installed = Installer.InstalledVersion;
                if (!Installer.IsInstalledCopy && installed != null && installed > Installer.SelfVersion)
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(Installer.InstalledExe,
                        string.Join(" ", Array.ConvertAll(args, a => "\"" + a + "\""))) { UseShellExecute = false });
                    return;
                }
                // 新しい版を開いた: 入っている exe (アイコンの先) を先に入れ替えておく (古い版が起動中でも)
                System.IO.Directory.CreateDirectory(Installer.InstallDir);
                Installer.UpdateInstalledExe();
            }
            catch (Exception) { }

            using (var mutex = new Mutex(false, "BionicRunnerPC-single-instance"))
            {
                bool first;
                try
                {
                    // 「管理者として開き直す」のときは、前のウィンドウが閉じるのを少し待つ
                    first = mutex.WaitOne(Array.IndexOf(args, "--elevated-restart") >= 0 ? 10000 : 0);
                }
                catch (AbandonedMutexException)
                {
                    first = true;
                }
                if (!first)
                {
                    MessageBox.Show(Installer.AppName + " はもう開いています。\n\n"
                                    + "新しい版 (" + Installer.VersionText + ") に入れ替えた場合は、開いている " + Installer.AppName
                                    + " を閉じてから、もう一度開いてください。", Installer.AppName);
                    return;
                }
                bool iconCreated = false;
                try
                {
                    // 実行したらデスクトップ (ホーム画面) とスタートメニューにアイコンを追加する
                    iconCreated = Installer.EnsureInstalled();
                    // .apk をエクスプローラーで「Android 実行ファイル」として見せる (Android の準備の前でも)
                    if (!Associations.OptedOut) Associations.RegisterApk();
                }
                catch (Exception e)
                {
                    MessageBox.Show("アイコンを作成できませんでした: " + e.Message, Installer.AppName);
                }
                Application.Run(new MainForm(args, iconCreated));
            }
        }
    }
}
