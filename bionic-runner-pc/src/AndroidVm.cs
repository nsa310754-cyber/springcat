using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Xml.Linq;

namespace BionicRunnerPC
{
    /// <summary>
    /// Windows で APK を動かすための Android。
    /// Google 公式の部品 (Android Emulator・Android 本体 (Google Play 付き)・adb) を公式の配布元から入れ、
    /// 仮想の Android 端末 "BionicAndroid" を作る。ISO は使わない (配布物はすべて zip)。
    /// APK は adb で入れ、Windows のスタートメニュー / デスクトップにアプリのアイコンを並べる。
    /// </summary>
    public static class AndroidVm
    {
        const string RepoBase = "https://dl.google.com/android/repository/";
        const string ImgBase = RepoBase + "sys-img/google_apis_playstore/";
        public const string AvdName = "BionicAndroid";
        const string Serial = "emulator-5554";

        public static string Root { get { return Path.Combine(Installer.DataDir, "android"); } }
        public static string Sdk { get { return Path.Combine(Root, "sdk"); } }
        static string AvdHome { get { return Path.Combine(Root, "avd"); } }
        public static string AppsDir { get { return Path.Combine(Root, "apps"); } }
        static string Cache { get { return Path.Combine(Root, "download"); } }
        static string EmulatorExe { get { return Path.Combine(Sdk, "emulator", "emulator.exe"); } }
        static string AdbExe { get { return Path.Combine(Sdk, "platform-tools", "adb.exe"); } }
        static string ReadyFile { get { return Path.Combine(Root, "ready.txt"); } }

        public static bool IsReady
        {
            get { return File.Exists(ReadyFile) && File.Exists(EmulatorExe) && File.Exists(AdbExe); }
        }

        /// <summary>入れた Android の版 (例 "Android 37 (Google Play)")</summary>
        public static string ImageName
        {
            get { try { return File.ReadAllLines(ReadyFile)[0]; } catch (Exception) { return ""; } }
        }

        // ================================================================ 準備

        public enum Outcome { Done, NeedReboot, Cancelled, Failed, Unsupported }

        /// <summary>Android を入れる。log に進み具合、confirm で利用者に確認</summary>
        public static Outcome Setup(Action<string> log, Func<string, bool> confirm)
        {
            try
            {
                return SetupInner(log, confirm);
            }
            catch (Exception e)
            {
                log("» 失敗しました: " + e.Message);
                return Outcome.Failed;
            }
        }

        static Outcome SetupInner(Action<string> log, Func<string, bool> confirm)
        {
            if (Wsl.HostArch() != "x86_64")
            {
                log("» ARM 版の Windows には、Google の Android Emulator (Windows 用) がありません。");
                return Outcome.Unsupported;
            }
            ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072 | (SecurityProtocolType)12288;
            Directory.CreateDirectory(Sdk);
            Directory.CreateDirectory(Cache);

            log("» Google の配布元から、部品の一覧を読んでいます");
            var repo = XDocument.Parse(GetString(RepoBase + "repository2-3.xml"));
            var imgs = XDocument.Parse(GetString(ImgBase + "sys-img2-3.xml"));
            var emulator = PickArchive(repo, p => p == "emulator");
            var tools = PickArchive(repo, p => p == "platform-tools");
            var image = PickSystemImage(imgs);
            if (emulator == null || tools == null || image == null) throw new Exception("必要な部品が配布元に見つかりませんでした");

            long total = emulator.Size + tools.Size + image.Size;
            DriveInfo drive = new DriveInfo(Path.GetPathRoot(Root));
            long need = total * 3 + (16L << 30);
            log("  エミュレーター " + emulator.Version + " / adb " + tools.Version + " / " + image.Display
                + "  (ダウンロード 約 " + (total >> 20) + " MB)");
            if (drive.AvailableFreeSpace < need
                && !confirm("ディスクの空きが約 " + (drive.AvailableFreeSpace >> 30) + " GB です。Android には約 "
                            + (need >> 30) + " GB 必要です (アプリのデータ用 16 GB を含む)。続けますか?"))
                return Outcome.Cancelled;

            Install(tools, RepoBase, Sdk, log);
            Install(emulator, RepoBase, Sdk, log);
            string imgDir = Path.Combine(Sdk, "system-images", image.ApiDir, "google_apis_playstore");
            Install(image, ImgBase, imgDir, log);
            Directory.CreateDirectory(Path.Combine(Sdk, "platforms")); // 古いエミュレーターが探すフォルダー

            // CPU の仮想化 (Windows Hypervisor Platform) が使えるか
            log("» 仮想化 (Windows Hypervisor Platform) を確認しています");
            var check = Run(EmulatorExe, "-accel-check", 120000);
            log("  " + check.Output.Replace("\n", " ").Trim());
            if (!Regex.IsMatch(check.Output, "(WHPX|AEHD|HAXM).*(usable|installed)", RegexOptions.IgnoreCase) || check.Code != 0)
            {
                if (!confirm("Android を速く動かすため、Windows の機能「Windows ハイパーバイザー プラットフォーム」を有効にします。\n"
                             + "管理者の確認が出たら「はい」を押してください。そのあと PC の再起動が必要です。"))
                    return Outcome.Cancelled;
                if (!EnableHypervisorPlatform()) return Outcome.Cancelled;
                WriteAvd(image);
                Installer.ResumeAfterReboot("--continue-android");
                return Outcome.NeedReboot;
            }

            WriteAvd(image);
            File.WriteAllText(ReadyFile, image.Display + "\n" + image.SysDir + "\n");
            try { Directory.Delete(Cache, true); } catch (Exception) { }
            Associations.RegisterApk();
            log("  ✔ Android の準備ができました (" + image.Display + ")");
            return Outcome.Done;
        }

        sealed class Archive
        {
            public string Path;       // 例 system-images;android-37.0;google_apis_playstore;x86_64
            public string Version;
            public string Url;
            public long Size;
            public string Sha1;
            public string Display;
            public string ApiDir;     // 例 android-37.0
            public string SysDir;     // SDK からの相対パス
        }

        static IEnumerable<XElement> Packages(XDocument d)
        {
            return d.Root.Elements().Where(e => e.Name.LocalName == "remotePackage");
        }

        static XElement Child(XElement e, string name)
        {
            return e == null ? null : e.Elements().FirstOrDefault(x => x.Name.LocalName == name);
        }

        static string Text(XElement e, params string[] path)
        {
            foreach (var p in path) e = Child(e, p);
            return e == null ? null : e.Value.Trim();
        }

        /// <summary>安定版 (channel-0) で Windows (x64) 用の、一番新しい版</summary>
        static Archive PickArchive(XDocument d, Func<string, bool> match)
        {
            Archive best = null;
            Version bestV = null;
            foreach (var p in Packages(d))
            {
                string path = (string)p.Attribute("path");
                if (path == null || !match(path)) continue;
                var ch = Child(p, "channelRef");
                if (ch == null || (string)ch.Attribute("ref") != "channel-0") continue;
                var rev = Child(p, "revision");
                var v = new Version(int.Parse(Text(rev, "major") ?? "0"), int.Parse(Text(rev, "minor") ?? "0"),
                                    int.Parse(Text(rev, "micro") ?? "0"));
                foreach (var a in Child(p, "archives").Elements())
                {
                    string os = Text(a, "host-os"), arch = Text(a, "host-arch");
                    if (os != "windows" || (arch != null && arch != "x64")) continue;
                    if (bestV == null || v > bestV)
                    {
                        bestV = v;
                        best = new Archive
                        {
                            Path = path, Version = v.ToString(), Url = Text(a, "complete", "url"),
                            Size = long.Parse(Text(a, "complete", "size")), Sha1 = Text(a, "complete", "checksum"),
                        };
                    }
                }
            }
            return best;
        }

        /// <summary>Google Play 付きの x86_64 の Android 本体で、正式版 (ベータ・カナリア等でない) の一番新しいもの</summary>
        static Archive PickSystemImage(XDocument d)
        {
            Archive best = null;
            double bestApi = 0;
            foreach (var p in Packages(d))
            {
                string path = (string)p.Attribute("path") ?? "";
                var m = Regex.Match(path, @"^system-images;android-(\d+(?:\.\d+)?);google_apis_playstore;x86_64$");
                if (!m.Success) continue;
                var ch = Child(p, "channelRef");
                if (ch == null || (string)ch.Attribute("ref") != "channel-0") continue;
                double api = double.Parse(m.Groups[1].Value, System.Globalization.CultureInfo.InvariantCulture);
                foreach (var a in Child(p, "archives").Elements())
                {
                    string os = Text(a, "host-os");
                    if (os != null && os != "windows") continue;
                    if (api > bestApi)
                    {
                        bestApi = api;
                        string apiDir = "android-" + m.Groups[1].Value;
                        best = new Archive
                        {
                            Path = path, Version = Text(p, "revision", "major"), Url = Text(a, "complete", "url"),
                            Size = long.Parse(Text(a, "complete", "size")), Sha1 = Text(a, "complete", "checksum"),
                            Display = "Android " + m.Groups[1].Value + " (Google Play)", ApiDir = apiDir,
                            SysDir = @"system-images\" + apiDir + @"\google_apis_playstore\x86_64\",
                        };
                    }
                }
            }
            return best;
        }

        static void Install(Archive a, string baseUrl, string dest, Action<string> log)
        {
            string zip = Path.Combine(Cache, a.Url);
            if (!File.Exists(zip) || Sha1(zip) != a.Sha1)
            {
                log("» ダウンロード中: " + a.Url + " (" + (a.Size >> 20) + " MB)");
                Download(baseUrl + a.Url, zip, log);
                if (Sha1(zip) != a.Sha1)
                {
                    File.Delete(zip);
                    throw new Exception(a.Url + " が壊れています (SHA-1 不一致)。もう一度試してください。");
                }
            }
            log("  ✔ SHA-1 を確認しました。展開しています: " + a.Url);
            Directory.CreateDirectory(dest);
            using (var z = ZipFile.OpenRead(zip))
            {
                string full = Path.GetFullPath(dest) + Path.DirectorySeparatorChar;
                foreach (var e in z.Entries)
                {
                    string target = Path.GetFullPath(Path.Combine(dest, e.FullName));
                    if (!target.StartsWith(full, StringComparison.OrdinalIgnoreCase)) continue; // zip の外へ出るパスは無視
                    if (e.FullName.EndsWith("/", StringComparison.Ordinal)) { Directory.CreateDirectory(target); continue; }
                    Directory.CreateDirectory(Path.GetDirectoryName(target));
                    e.ExtractToFile(target, true);
                }
            }
            File.Delete(zip);
        }

        /// <summary>仮想の Android 端末 (AVD) の設定ファイルを書く (Android Studio の Device Manager が作るものと同じ形)</summary>
        static void WriteAvd(Archive image)
        {
            string avd = Path.Combine(AvdHome, AvdName + ".avd");
            Directory.CreateDirectory(avd);
            File.WriteAllText(Path.Combine(AvdHome, AvdName + ".ini"),
                "avd.ini.encoding=UTF-8\npath=" + avd + "\npath.rel=avd\\" + AvdName + ".avd\ntarget=" + image.ApiDir + "\n");
            int cores = Math.Max(2, Math.Min(4, Environment.ProcessorCount / 2));
            var cfg = new StringBuilder();
            cfg.Append("AvdId=").Append(AvdName).Append('\n')
               .Append("avd.ini.displayname=Bionic Android\n")
               .Append("avd.ini.encoding=UTF-8\n")
               .Append("abi.type=x86_64\nhw.cpu.arch=x86_64\n")
               .Append("image.sysdir.1=").Append(image.SysDir).Append('\n')
               .Append("tag.id=google_apis_playstore\ntag.display=Google Play\n")
               .Append("PlayStore.enabled=true\n")
               .Append("hw.cpu.ncore=").Append(cores).Append('\n')
               .Append("hw.ramSize=4096\nvm.heapSize=512\n")
               .Append("hw.lcd.width=1080\nhw.lcd.height=2400\nhw.lcd.density=420\n")
               .Append("hw.keyboard=yes\n")                   // PC のキーボードで文字を打てる
               .Append("hw.mainKeys=no\nhw.dPad=no\nhw.trackBall=no\n")
               .Append("hw.gpu.enabled=yes\nhw.gpu.mode=auto\n")
               .Append("hw.audioInput=yes\nhw.audioOutput=yes\n")
               .Append("hw.camera.back=virtualscene\nhw.camera.front=emulated\n")
               .Append("hw.sdCard=yes\nsdcard.size=2G\n")
               .Append("disk.dataPartition.size=16G\n")
               .Append("fastboot.forceColdBoot=no\nfastboot.forceFastBoot=yes\n")   // 2 回目からは前回の続きから速く起動
               .Append("showDeviceFrame=no\nskin.dynamic=yes\nhw.initialOrientation=portrait\n")
               .Append("runtime.network.latency=none\nruntime.network.speed=full\n");
            File.WriteAllText(Path.Combine(avd, "config.ini"), cfg.ToString());
        }

        static bool EnableHypervisorPlatform()
        {
            var psi = new ProcessStartInfo("dism.exe",
                "/online /enable-feature /featurename:HypervisorPlatform /all /norestart") { Verb = "runas", UseShellExecute = true };
            try
            {
                using (var p = Process.Start(psi)) p.WaitForExit();
                return true;
            }
            catch (System.ComponentModel.Win32Exception)
            {
                return false;
            }
        }

        // ============================================================ 起動・停止

        sealed class Result { public int Code; public string Output = ""; }

        /// <summary>
        /// 出力を受け取って実行する設定。(文字コードの指定は出力を受け取るときだけ有効で、
        /// 受け取らないのに指定すると Windows の .NET は例外になる)
        /// </summary>
        static ProcessStartInfo Psi(string exe, string args)
        {
            var psi = new ProcessStartInfo(exe, args)
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
            };
            SetEnv(psi);
            return psi;
        }

        static void SetEnv(ProcessStartInfo psi)
        {
            psi.EnvironmentVariables["ANDROID_SDK_ROOT"] = Sdk;
            psi.EnvironmentVariables["ANDROID_HOME"] = Sdk;
            psi.EnvironmentVariables["ANDROID_AVD_HOME"] = AvdHome;
        }

        static string EmulatorLog { get { return Path.Combine(Root, "emulator.log"); } }

        /// <summary>エミュレーターの本体 (qemu) が動いているか (起動の途中で adb からまだ見えないときも含む)</summary>
        static bool EmulatorProcessAlive
        {
            get
            {
                foreach (var name in new[] { "qemu-system-x86_64", "qemu-system-x86_64-headless", "emulator" })
                {
                    try { if (Process.GetProcessesByName(name).Length > 0) return true; } catch (Exception) { }
                }
                return false;
            }
        }

        static Result Run(string exe, string args, int timeoutMs = 120000)
        {
            var r = new Result();
            using (var p = Process.Start(Psi(exe, args)))
            {
                var err = new StringBuilder();
                var t = new Thread(() => { try { err.Append(p.StandardError.ReadToEnd()); } catch (Exception) { } }) { IsBackground = true };
                t.Start();
                string o = p.StandardOutput.ReadToEnd();
                if (!p.WaitForExit(timeoutMs)) { try { p.Kill(); } catch (Exception) { } r.Code = -2; }
                else r.Code = p.ExitCode;
                t.Join(3000);
                r.Output = (o + err).Trim();
            }
            return r;
        }

        static Result Adb(string args, int timeoutMs = 120000)
        {
            return Run(AdbExe, "-s " + Serial + " " + args, timeoutMs);
        }

        public static bool IsRunning
        {
            get
            {
                if (!IsReady) return false;
                var r = Run(AdbExe, "devices", 30000);
                return r.Output.Split('\n').Any(l => l.StartsWith(Serial, StringComparison.Ordinal) && l.Contains("device"));
            }
        }

        /// <summary>Android を起動し、使えるようになるまで待つ (最初の起動は数分かかる)</summary>
        public static bool EnsureRunning(Action<string> log)
        {
            if (!IsReady) { log("Android がまだ準備されていません"); return false; }
            Process starter = null;
            if (!IsRunning && !EmulatorProcessAlive)
            {
                log("Android を起動しています…");
                // エミュレーターの出力はファイルに残す (起動に失敗したとき理由を見せるため)。
                // このアプリが先に終わってもエミュレーターが困らないよう、受け取り口は cmd のファイルへの書き出しにする
                var psi = new ProcessStartInfo("cmd.exe",
                    "/c \"\"" + EmulatorExe + "\" -avd " + AvdName + " -port 5554 -no-boot-anim -gpu auto > \""
                    + EmulatorLog + "\" 2>&1\"")
                { UseShellExecute = false, CreateNoWindow = true };
                SetEnv(psi);
                starter = Process.Start(psi);
            }
            Run(AdbExe, "start-server", 60000);
            var until = DateTime.Now.AddMinutes(10);
            int dots = 0;
            while (DateTime.Now < until)
            {
                if (starter != null && starter.HasExited)
                {
                    log("Android (エミュレーター) が途中で終了しました:\n" + Tail(EmulatorLog, 12));
                    return false;
                }
                var r = Adb("shell getprop sys.boot_completed", 20000);
                if (r.Code == 0 && r.Output.Trim() == "1")
                {
                    log("Android が起動しました");
                    return true;
                }
                if (++dots % 10 == 0) log("Android の起動を待っています… (初めての起動は数分かかります)");
                Thread.Sleep(3000);
            }
            log("Android が起動しませんでした (10 分待ちました)。エミュレーターの記録:\n" + Tail(EmulatorLog, 12));
            return false;
        }

        static string Tail(string path, int lines)
        {
            try
            {
                using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                using (var r = new StreamReader(f, Encoding.UTF8))
                {
                    var all = r.ReadToEnd().Replace("\r", "").Split('\n').Where(l => l.Trim().Length > 0).ToArray();
                    return string.Join("\n", all.Skip(Math.Max(0, all.Length - lines)));
                }
            }
            catch (Exception)
            {
                return "(記録がありません)";
            }
        }

        public static void Stop()
        {
            if (IsReady) Adb("emu kill", 30000);
        }

        // ========================================================= APK の導入

        public sealed class Installed
        {
            public string Package;
            public string Label;
            public string Activity;
            public string IconFile;
            public string Version = "";
        }

        /// <summary>
        /// APK (または .apks / .xapk = 分割 APK をまとめた zip) を入れる。
        /// 成功したら、Windows のスタートメニューとデスクトップにアプリのアイコンを置く。
        /// </summary>
        public static Installed InstallPackage(string path, Action<string> log)
        {
            string ext = Path.GetExtension(path).ToLowerInvariant();
            var apks = new List<string>();
            string tmp = null;
            var obbs = new List<KeyValuePair<string, string>>(); // ローカル → 端末のパス
            ApkInfo info;
            List<string> before = null;
            try
            {
                if (ext == ".apks" || ext == ".xapk" || ext == ".apkm")
                {
                    tmp = Path.Combine(Path.GetTempPath(), "bionic-runner-apk-" + Guid.NewGuid().ToString("N"));
                    Directory.CreateDirectory(tmp);
                    using (var z = ZipFile.OpenRead(path))
                    {
                        int n = 0;
                        foreach (var e in z.Entries)
                        {
                            if (e.FullName.EndsWith(".apk", StringComparison.OrdinalIgnoreCase))
                            {
                                string f = Path.Combine(tmp, (n++) + ".apk");
                                e.ExtractToFile(f);
                                apks.Add(f);
                            }
                            else if (e.FullName.EndsWith(".obb", StringComparison.OrdinalIgnoreCase)
                                     && e.FullName.StartsWith("Android/obb/", StringComparison.OrdinalIgnoreCase))
                            {
                                string f = Path.Combine(tmp, (n++) + ".obb");
                                e.ExtractToFile(f);
                                obbs.Add(new KeyValuePair<string, string>(f, "/sdcard/" + e.FullName));
                            }
                        }
                    }
                    if (apks.Count == 0) throw new Exception("中に APK がありません");
                    // 本体 (split の付いていないもの) を先頭に
                    apks = apks.OrderBy(a => { try { return ApkInfo.Read(a).SplitName == null ? 0 : 1; } catch (Exception) { return 2; } }).ToList();
                }
                else
                {
                    apks.Add(path);
                }
                try
                {
                    info = ApkInfo.Read(apks[0]);
                    log(info.Label + " (" + info.Package + " " + info.VersionName + ") を入れます");
                }
                catch (Exception e)
                {
                    // 中身を読み切れない APK でも、Android 自身は入れられることがある。入れたあとで名前を調べる
                    log("APK の中身を読み切れませんでした (" + e.Message + ")。そのまま入れてみます");
                    info = null;
                }
                if (info != null && info.Signatures.Count == 0) throw new Exception("署名の無い APK は Android に入れられません");

                if (!EnsureRunning(log)) return null;
                before = info == null ? ThirdPartyPackages() : null;
                log("インストールしています…");
                string quoted = string.Join(" ", apks.Select(a => "\"" + a + "\""));
                var r = apks.Count == 1 ? Adb("install -r -d " + quoted, 600000) : Adb("install-multiple -r -d " + quoted, 600000);
                if (r.Code != 0 || !r.Output.Contains("Success"))
                    throw new Exception(Explain(r.Output));
                foreach (var o in obbs)
                {
                    log("追加データ (OBB) を送っています…");
                    Adb("shell mkdir -p \"" + o.Value.Substring(0, o.Value.LastIndexOf('/')) + "\"", 60000);
                    Adb("push \"" + o.Key + "\" \"" + o.Value + "\"", 1800000);
                }
            }
            finally
            {
                if (tmp != null) try { Directory.Delete(tmp, true); } catch (Exception) { }
            }

            if (info == null)
            {
                info = new ApkInfo();
                var added = ThirdPartyPackages().Except(before ?? new List<string>()).FirstOrDefault();
                info.Package = added ?? Path.GetFileNameWithoutExtension(path);
                info.Label = Path.GetFileNameWithoutExtension(path);
                info.LauncherActivity = added != null ? ResolveLauncher(added) : null;
            }
            var app = new Installed { Package = info.Package, Label = info.Label, Activity = info.LauncherActivity,
                                      Version = info.VersionName };
            SaveApp(app, info.IconPng);
            if (app.Activity != null) Installer.AddAndroidShortcut(app);
            // Windows の「設定 → アプリ」にも並べる (そこからアンインストールできる)
            Installer.RegisterAndroidUninstall(app, new FileInfo(path).Length);
            log("インストールしました: " + info.Label);
            return app;
        }

        /// <summary>Android に入っている (利用者が入れた) アプリのパッケージ名の一覧</summary>
        static List<string> ThirdPartyPackages()
        {
            var r = Adb("shell pm list packages -3", 60000);
            return r.Output.Split('\n').Select(l => l.Trim()).Where(l => l.StartsWith("package:", StringComparison.Ordinal))
                    .Select(l => l.Substring(8)).ToList();
        }

        /// <summary>Android 自身に起動画面を尋ねる (例 "com.example/.MainActivity")</summary>
        static string ResolveLauncher(string package)
        {
            var r = Adb("shell cmd package resolve-activity --brief -c android.intent.category.LAUNCHER " + package, 60000);
            var last = r.Output.Split('\n').Select(l => l.Trim()).LastOrDefault(l => l.Contains("/"));
            if (last == null) return null;
            string act = last.Substring(last.IndexOf('/') + 1);
            return act.StartsWith(".", StringComparison.Ordinal) ? package + act : act;
        }

        /// <summary>adb install の失敗理由を日本語で</summary>
        static string Explain(string output)
        {
            var m = Regex.Match(output, @"INSTALL_[A-Z_]+");
            string code = m.Success ? m.Value : "";
            switch (code)
            {
                case "INSTALL_FAILED_NO_MATCHING_ABIS":
                    return "この APK は ARM 専用のネイティブ部品だけを持っていて、PC の Android (x86_64) では動きません。";
                case "INSTALL_FAILED_UPDATE_INCOMPATIBLE":
                    return "同じアプリが別の署名で入っています。先に「アンインストール」してから入れ直してください。";
                case "INSTALL_FAILED_OLDER_SDK":
                    return "この PC の Android より新しい Android が必要なアプリです。";
                case "INSTALL_FAILED_MISSING_SPLIT":
                    return "分割 APK の一部が足りません。.apks / .xapk の形で全部まとめて入れてください。";
                case "INSTALL_PARSE_FAILED_NO_CERTIFICATES":
                    return "署名が無い (または壊れた) APK です。";
                case "INSTALL_FAILED_INSUFFICIENT_STORAGE":
                    return "Android の空き容量が足りません。";
                default:
                    return "インストールに失敗しました: " + output;
            }
        }

        static void SaveApp(Installed app, byte[] iconPng)
        {
            Directory.CreateDirectory(AppsDir);
            string baseName = Path.Combine(AppsDir, app.Package);
            if (iconPng != null)
            {
                File.WriteAllBytes(baseName + ".png", iconPng);
                ApkInfo.SaveIco(iconPng, baseName + ".ico");
                app.IconFile = baseName + ".ico";
            }
            File.WriteAllLines(baseName + ".txt", new[] { app.Package, app.Label, app.Activity ?? "", app.Version ?? "" }, Encoding.UTF8);
        }

        /// <summary>このアプリで入れた Android アプリの一覧</summary>
        public static List<Installed> List()
        {
            var list = new List<Installed>();
            if (!Directory.Exists(AppsDir)) return list;
            foreach (var f in Directory.GetFiles(AppsDir, "*.txt"))
            {
                try
                {
                    var l = File.ReadAllLines(f, Encoding.UTF8);
                    string ico = Path.ChangeExtension(f, ".ico");
                    list.Add(new Installed
                    {
                        Package = l[0], Label = l.Length > 1 ? l[1] : l[0], Activity = l.Length > 2 && l[2].Length > 0 ? l[2] : null,
                        IconFile = File.Exists(ico) ? ico : null,
                        Version = l.Length > 3 ? l[3] : "",
                    });
                }
                catch (Exception) { }
            }
            return list.OrderBy(a => a.Label).ToList();
        }

        public static Installed Find(string package)
        {
            return List().FirstOrDefault(a => a.Package == package);
        }

        /// <summary>アプリを開く (Android が止まっていれば起動してから)</summary>
        public static bool Launch(string package, Action<string> log)
        {
            if (!EnsureRunning(log)) return false;
            var app = Find(package);
            Result r;
            if (app != null && app.Activity != null)
                r = Adb("shell am start -n " + package + "/" + app.Activity, 60000);
            else
                r = Adb("shell monkey -p " + package + " -c android.intent.category.LAUNCHER 1", 60000);
            if (r.Code != 0 || r.Output.Contains("Error"))
            {
                log("開けませんでした: " + r.Output);
                return false;
            }
            log((app != null ? app.Label : package) + " を開きました");
            return true;
        }

        /// <summary>
        /// Android アプリを消す (Android から消し、Windows のアイコンと「設定 → アプリ」の項目も消す)。
        /// Android が無くなっている (削除済み) ときは、Windows 側の項目だけを消す
        /// </summary>
        public static bool Uninstall(string package, Action<string> log)
        {
            var app = Find(package);
            string label = app != null ? app.Label : package;
            if (IsReady)
            {
                if (!EnsureRunning(log)) return false;
                log(label + " をアンインストールしています…");
                var r = Adb("uninstall " + package, 120000);
                if (!r.Output.Contains("Success") && !r.Output.Contains("Unknown package") && !r.Output.Contains("not installed"))
                {
                    log("アンインストールできませんでした: " + r.Output);
                    return false;
                }
            }
            Installer.RemoveAndroidShortcut(label);
            Installer.RemoveAndroidUninstall(package);
            foreach (var ext in new[] { ".txt", ".png", ".ico" })
                try { File.Delete(Path.Combine(AppsDir, package + ext)); } catch (Exception) { }
            log("アンインストールしました: " + label);
            return true;
        }

        /// <summary>Android ごと消す (アプリとそのデータもすべて)</summary>
        /// <summary>Android が使っているディスクの量 (バイト)</summary>
        public static long DiskUsage()
        {
            long total = 0;
            try
            {
                if (Directory.Exists(Root))
                    foreach (var f in new DirectoryInfo(Root).EnumerateFiles("*", SearchOption.AllDirectories))
                        try { total += f.Length; } catch (Exception) { }
            }
            catch (Exception) { }
            return total;
        }

        /// <summary>
        /// Android を丸ごと削除する (「Android を準備」の逆)。エミュレーター・Android 本体・端末・
        /// 入れたアプリとそのデータ、Windows のアイコンと「設定 → アプリ」の項目をすべて消す。
        /// APK の関連付け (「Android 実行ファイル」の表示) は残すので、また APK を開けば準備からやり直せる
        /// </summary>
        public static void RemoveAll(Action<string> log = null)
        {
            if (log == null) log = _ => { };
            if (IsReady)
            {
                log("Android を停止しています…");
                try { Stop(); } catch (Exception) { }
                try { Run(AdbExe, "kill-server", 30000); } catch (Exception) { }
            }
            // エミュレーターが終わるまで待つ (使用中のファイルは消せないため)
            for (int i = 0; i < 30 && EmulatorProcessAlive; i++) Thread.Sleep(1000);
            foreach (var name in new[] { "qemu-system-x86_64", "qemu-system-x86_64-headless", "emulator", "adb" })
            {
                try
                {
                    foreach (var p in Process.GetProcessesByName(name))
                        if (SafeMainModule(p).StartsWith(Root, StringComparison.OrdinalIgnoreCase)) p.Kill();
                }
                catch (Exception) { }
            }
            foreach (var a in List())
            {
                Installer.RemoveAndroidShortcut(a.Label);
                Installer.RemoveAndroidUninstall(a.Package);
            }
            log("ファイルを削除しています…");
            for (int i = 0; i < 5; i++)
            {
                try { if (Directory.Exists(Root)) Directory.Delete(Root, true); break; }
                catch (Exception) { Thread.Sleep(2000); }
            }
            log(Directory.Exists(Root) ? "一部のファイルを消せませんでした (PC を再起動してから、もう一度削除してください): " + Root
                                       : "Android を削除しました");
        }

        static string SafeMainModule(Process p)
        {
            try { return p.MainModule.FileName ?? ""; } catch (Exception) { return ""; }
        }

        // ======================================================== ダウンロード

        static string GetString(string url)
        {
            using (var wc = new WebClient())
            {
                wc.Encoding = Encoding.UTF8;
                wc.Headers[HttpRequestHeader.UserAgent] = "BionicRunnerPC/1.4";
                return wc.DownloadString(url);
            }
        }

        static void Download(string url, string dst, Action<string> log)
        {
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.UserAgent = "BionicRunnerPC/1.4";
            using (var resp = (HttpWebResponse)req.GetResponse())
            using (var s = resp.GetResponseStream())
            using (var f = File.Create(dst + ".part"))
            {
                long total = resp.ContentLength, got = 0;
                int last = -1;
                var buf = new byte[1 << 20];
                int n;
                while ((n = s.Read(buf, 0, buf.Length)) > 0)
                {
                    f.Write(buf, 0, n);
                    got += n;
                    int pct = total > 0 ? (int)(got * 100 / total) : -1;
                    if (pct >= 0 && pct / 5 != last / 5)
                    {
                        last = pct;
                        log("  " + pct + "% (" + (got >> 20) + " / " + (total >> 20) + " MB)");
                    }
                }
            }
            if (File.Exists(dst)) File.Delete(dst);
            File.Move(dst + ".part", dst);
        }

        static string Sha1(string path)
        {
            using (var sha = SHA1.Create())
            using (var f = File.OpenRead(path))
            {
                var sb = new StringBuilder();
                foreach (var b in sha.ComputeHash(f)) sb.Append(b.ToString("x2"));
                return sb.ToString();
            }
        }
    }
}
