// Strike Series SNES Collection - Builder.
// A window around build.bat: it finds your Desert / Jungle / Urban Strike (USA) ROMs anywhere in
// this folder and its subfolders (any file name: each file's SHA-1 says which game it is), lets you
// pick the folder for StrikeCollection.exe (this folder by default), runs the build with a progress
// bar and log, puts everything the collection loads next to it, and offers to start it.
// Build with build_builder.bat (uses the C# compiler that ships with Windows / .NET Framework 4).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

[assembly: System.Reflection.AssemblyTitle("Strike Series SNES Collection Builder")]
[assembly: System.Reflection.AssemblyProduct("Strike Series SNES Collection")]
[assembly: System.Reflection.AssemblyVersion("1.0.0.0")]
[assembly: System.Reflection.AssemblyFileVersion("1.0.0.0")]

namespace StrikeBuilder
{
    static class Program
    {
        [DllImport("user32.dll")]
        static extern bool SetProcessDPIAware();

        [STAThread]
        static void Main()
        {
            try { SetProcessDPIAware(); } catch { }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new BuilderForm());
        }
    }

    class Game
    {
        public string Id, Name, Sha1;
        public TextBox Box;
        public Label State;
        public Button Browse;
        public Game(string id, string name, string sha1) { Id = id; Name = name; Sha1 = sha1; }
    }

    class BuilderForm : Form
    {
        const string Version = "1.0";
        const int Steps = 5;
        const string ExeName = "StrikeCollection.exe";

        // SHA-1 of each ROM without a 512-byte copier header (dumps with one are accepted too)
        readonly Game[] games =
        {
            new Game("ds", "Desert Strike", "b9f0e2cfac1ee39140cd495c8e9de99bc6d9d3e1"),
            new Game("js", "Jungle Strike", "8a37f3c440623306d7b60a484a9f83bd0daace26"),
            new Game("us", "Urban Strike", "6ba4a5b8ba4552b6d1a6b8db20182092e5c8f884"),
        };
        // what the collection loads from its own folder (copied when it is built somewhere else)
        static readonly string[] RuntimeFiles = { "SDL2.dll", "strike_ui.bin", "logo.png", "desertstrike1.png", "junglestrike1.png", "urbanstrike1.png" };
        static readonly string[] RuntimeFolders = { "altcovers", "extras" };

        readonly string baseDir = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
        readonly string script;
        readonly string logPath;

        TextBox outBox, logBox;
        Button outBrowse, buildButton, cancelButton, launchButton, openButton;
        Label stepLabel;
        ProgressBar progress;
        Process proc;
        StreamWriter logFile;
        int step;
        bool cancelled;
        string lastError, outputDir;
        static readonly Regex StepRx = new Regex(@"^STEP (\d)/" + Steps + @": (.*)$");
        static readonly Regex NinjaRx = new Regex(@"^\[(\d+)/(\d+)\]");

        public BuilderForm()
        {
            script = Path.Combine(baseDir, "build.bat");
            logPath = Path.Combine(baseDir, "builder_log.txt");

            Text = "Strike Series SNES Collection - Builder v" + Version;
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }
            Font = new Font("Segoe UI", 9f);
            AutoScaleMode = AutoScaleMode.Dpi;
            ClientSize = new Size(820, 640);
            MinimumSize = new Size(640, 500);
            StartPosition = FormStartPosition.CenterScreen;

            var layout = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new Padding(12), ColumnCount = 4, RowCount = 9 };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            for (int i = 0; i < 8; i++)
                layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            Controls.Add(layout);

            var intro = new Label
            {
                AutoSize = true,
                MaximumSize = new Size(780, 0),
                Margin = new Padding(3, 0, 3, 10),
                Text = "Builds StrikeCollection.exe from your own Desert Strike, Jungle Strike and Urban Strike (USA) SNES ROMs. " +
                       "ROMs anywhere in this folder or its subfolders are found for you; a game without its ROM is shown greyed out. " +
                       "Needs Python 3 and Visual Studio Build Tools with \"Desktop development with C++\" - see README.md. " +
                       "The first build takes a few minutes.",
            };
            layout.Controls.Add(intro, 0, 0);
            layout.SetColumnSpan(intro, 4);

            int row = 1;
            foreach (var g in games)
            {
                var game = g;
                layout.Controls.Add(MakeLabel(g.Name + ":"), 0, row);
                g.Box = new TextBox { Dock = DockStyle.Fill };
                g.Box.TextChanged += delegate { Check(game); };
                layout.Controls.Add(g.Box, 1, row);
                g.Browse = new Button { Text = "Browse...", AutoSize = true };
                g.Browse.Click += delegate { BrowseRom(game); };
                layout.Controls.Add(g.Browse, 2, row);
                g.State = new Label { AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(3, 7, 3, 3), Width = 90 };
                layout.Controls.Add(g.State, 3, row);
                row++;
            }

            layout.Controls.Add(MakeLabel("Output folder:"), 0, row);
            outBox = new TextBox { Dock = DockStyle.Fill, Text = baseDir };   // next to builder.exe; Browse... picks another
            layout.Controls.Add(outBox, 1, row);
            outBrowse = new Button { Text = "Browse...", AutoSize = true };
            outBrowse.Click += delegate { BrowseFolder(); };
            layout.Controls.Add(outBrowse, 2, row);
            row++;

            var buttons = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Fill, Margin = new Padding(0, 8, 0, 4) };
            buildButton = new Button { Text = "Build", AutoSize = true, Padding = new Padding(16, 2, 16, 2) };
            buildButton.Click += delegate { StartBuild(); };
            cancelButton = new Button { Text = "Cancel", AutoSize = true, Enabled = false };
            cancelButton.Click += delegate { CancelBuild(); };
            launchButton = new Button { Text = "Play", AutoSize = true, Visible = false };
            launchButton.Click += delegate { Launch(); };
            openButton = new Button { Text = "Open output folder", AutoSize = true, Visible = false };
            openButton.Click += delegate { Process.Start("explorer.exe", "\"" + (outputDir ?? outBox.Text) + "\""); };
            buttons.Controls.AddRange(new Control[] { buildButton, cancelButton, launchButton, openButton });
            layout.Controls.Add(buttons, 0, row);
            layout.SetColumnSpan(buttons, 4);
            row++;

            stepLabel = new Label { AutoSize = true, Text = "Ready.", Margin = new Padding(3, 4, 3, 4) };
            layout.Controls.Add(stepLabel, 0, row);
            layout.SetColumnSpan(stepLabel, 4);
            row++;

            progress = new ProgressBar { Dock = DockStyle.Fill, Maximum = 1000, Height = 18 };
            layout.Controls.Add(progress, 0, row);
            layout.SetColumnSpan(progress, 4);
            row++;

            logBox = new TextBox
            {
                Dock = DockStyle.Fill,
                Multiline = true,
                ReadOnly = true,
                ScrollBars = ScrollBars.Both,
                WordWrap = false,
                Font = new Font("Consolas", 9f),
                BackColor = SystemColors.Window,
            };
            layout.Controls.Add(logBox, 0, row);
            layout.SetColumnSpan(logBox, 4);

            FormClosing += OnClosing;
            if (!File.Exists(script) || !File.Exists(Path.Combine(baseDir, "tools", "recomp.py")))
            {
                AppendLog("Could not find build.bat next to builder.exe. Keep builder.exe in the folder it was released in.");
                buildButton.Enabled = false;
                return;
            }
            Shown += delegate { FindRoms(); };
        }

        static Label MakeLabel(string text)
        {
            return new Label { Text = text, AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(3, 7, 3, 3) };
        }

        // ------------------------------------------------------------------ ROMs
        static string Hex(byte[] h)
        {
            var sb = new StringBuilder();
            foreach (var b in h) sb.Append(b.ToString("x2"));
            return sb.ToString();
        }

        // which game this file is, or null
        Game Identify(string path)
        {
            try
            {
                var fi = new FileInfo(path);
                long n = fi.Length;
                if (n != 0x100000 && n != 0x200000 && n != 0x100200 && n != 0x200200) return null;
                byte[] d = File.ReadAllBytes(path);
                using (var sha = SHA1.Create())
                {
                    string a = Hex(sha.ComputeHash(d));
                    string b = n % 0x8000 == 512 ? Hex(sha.ComputeHash(d, 512, d.Length - 512)) : "";
                    foreach (var g in games)
                        if (a == g.Sha1 || b == g.Sha1) return g;
                }
            }
            catch { }
            return null;
        }

        bool IsGame(Game g, string path) { return File.Exists(path) && Identify(path) == g; }

        void Check(Game g)
        {
            string p = g.Box.Text.Trim().Trim('"');
            if (p.Length == 0) { g.State.Text = "not found"; g.State.ForeColor = Color.DimGray; }
            else if (IsGame(g, p)) { g.State.Text = "OK"; g.State.ForeColor = Color.ForestGreen; }
            else { g.State.Text = "wrong file"; g.State.ForeColor = Color.Firebrick; }
        }

        // remembered paths (roms.txt from an earlier build), then every file in this folder and its
        // subfolders with a ROM's size
        void FindRoms()
        {
            UseWaitCursor = true;
            var found = new Dictionary<Game, string>();
            try
            {
                string txt = Path.Combine(baseDir, "roms.txt");
                if (File.Exists(txt))
                    foreach (var line in File.ReadAllLines(txt))
                    {
                        int eq = line.IndexOf('=');
                        if (eq < 0) continue;
                        string p = line.Substring(eq + 1).Trim();
                        var g = Identify(p);
                        if (g != null && !found.ContainsKey(g)) found[g] = p;
                    }
            }
            catch { }
            Scan(baseDir, 0, found);
            foreach (var g in games)
            {
                string p;
                g.Box.Text = found.TryGetValue(g, out p) ? p : "";
                Check(g);
            }
            UseWaitCursor = false;
            if (found.Count == 0)
                AppendLog("No ROMs found in this folder. Put your .sfc files anywhere in it (or choose them with Browse...).");
            else
                AppendLog("Found " + found.Count + " of 3 ROMs. Choose an output folder if you want it elsewhere, then press Build.");
        }

        void Scan(string dir, int depth, Dictionary<Game, string> found)
        {
            if (depth > 8 || found.Count == games.Length) return;
            try
            {
                foreach (var f in Directory.GetFiles(dir))
                {
                    if (found.Count == games.Length) return;
                    var g = Identify(f);
                    if (g != null && !found.ContainsKey(g)) found[g] = f;
                }
                foreach (var sub in Directory.GetDirectories(dir))
                {
                    string name = Path.GetFileName(sub);
                    if (depth == 0 && (name.Equals(".git", StringComparison.OrdinalIgnoreCase) || name.Equals("build", StringComparison.OrdinalIgnoreCase) ||
                                       name.Equals("gen", StringComparison.OrdinalIgnoreCase)))
                        continue;
                    if ((File.GetAttributes(sub) & FileAttributes.ReparsePoint) != 0) continue;
                    Scan(sub, depth + 1, found);
                }
            }
            catch { }
        }

        void BrowseRom(Game g)
        {
            using (var dlg = new OpenFileDialog { Title = "Choose your " + g.Name + " (USA) ROM", Filter = "SNES ROM (*.sfc;*.smc)|*.sfc;*.smc|All files (*.*)|*.*" })
            {
                string cur = g.Box.Text.Trim().Trim('"');
                dlg.InitialDirectory = File.Exists(cur) ? Path.GetDirectoryName(cur) : baseDir;
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                var which = Identify(dlg.FileName);
                if (which == null)
                {
                    MessageBox.Show(this, "That file is not one of the Strike (USA) ROMs this collection is made for.", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    return;
                }
                which.Box.Text = dlg.FileName;   // filed under whichever game it is
            }
        }

        void BrowseFolder()
        {
            using (var dlg = new FolderBrowserDialog { Description = "Choose where StrikeCollection.exe should go", ShowNewFolderButton = true })
            {
                if (Directory.Exists(outBox.Text))
                    dlg.SelectedPath = outBox.Text;
                if (dlg.ShowDialog(this) == DialogResult.OK)
                    outBox.Text = dlg.SelectedPath;
            }
        }

        // ------------------------------------------------------------------ build
        void SetRunning(bool running)
        {
            buildButton.Enabled = !running;
            cancelButton.Enabled = running;
            outBox.Enabled = outBrowse.Enabled = !running;
            foreach (var g in games) g.Box.Enabled = g.Browse.Enabled = !running;
            if (running)
                launchButton.Visible = openButton.Visible = false;
        }

        static string FullDir(string p)
        {
            try { return Path.GetFullPath(p).TrimEnd('\\'); } catch { return p.TrimEnd('\\'); }
        }

        void StartBuild()
        {
            int have = 0;
            var lines = new List<string>();
            foreach (var g in games)
            {
                string p = g.Box.Text.Trim().Trim('"');
                if (p.Length == 0) continue;
                if (!IsGame(g, p))
                {
                    MessageBox.Show(this, "The " + g.Name + " file is not the (USA) ROM this collection is made for:\n" + p, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    return;
                }
                lines.Add(g.Id + "=" + Path.GetFullPath(p));
                have++;
            }
            if (have == 0)
            {
                MessageBox.Show(this, "Choose at least one ROM (Desert Strike, Jungle Strike or Urban Strike, USA).", Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            string output = outBox.Text.Trim().Trim('"');
            if (output.Length == 0) output = baseDir;
            outputDir = FullDir(output);
            outBox.Text = outputDir;
            try
            {
                Directory.CreateDirectory(outputDir);
                File.WriteAllLines(Path.Combine(baseDir, "roms.txt"), lines.ToArray());   // build.bat reads the paths from here
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, "Could not write to the folder: " + ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }

            logBox.Clear();
            try { logFile = new StreamWriter(logPath, false, new UTF8Encoding(false)) { AutoFlush = true }; } catch { logFile = null; }
            step = 0;
            cancelled = false;
            lastError = null;
            progress.Value = 0;
            stepLabel.Text = "Starting...";
            SetRunning(true);

            var psi = new ProcessStartInfo("cmd.exe", "/d /c \"\"" + script + "\" Release\"")
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                WorkingDirectory = baseDir,
            };
            proc = new Process { StartInfo = psi, EnableRaisingEvents = true };
            proc.OutputDataReceived += (s, e) => { if (e.Data != null) BeginInvoke(new Action<string>(OnLine), e.Data); };
            proc.ErrorDataReceived += (s, e) => { if (e.Data != null) BeginInvoke(new Action<string>(OnLine), e.Data); };
            proc.Exited += (s, e) => BeginInvoke(new Action(OnExited));
            try
            {
                proc.Start();
                proc.BeginOutputReadLine();
                proc.BeginErrorReadLine();
            }
            catch (Exception ex)
            {
                AppendLog("Could not start the build: " + ex.Message);
                SetRunning(false);
                proc = null;
            }
        }

        void OnLine(string line)
        {
            if (line.Contains("vswhere.exe' is not recognized") || line == "operable program or batch file.") return;   // harmless
            AppendLog(line);
            var m = StepRx.Match(line);
            if (m.Success)
            {
                step = int.Parse(m.Groups[1].Value);
                stepLabel.Text = "Step " + step + " of " + Steps + ": " + m.Groups[2].Value;
                SetProgress(step - 1, 0);
                return;
            }
            if (line.Contains("not found") && (line.StartsWith("Python") || line.StartsWith("Visual Studio")))
                lastError = lastError ?? line;
            if (line.Contains("error") && lastError == null && step == 4)
                lastError = line;
            var n = NinjaRx.Match(line);
            if (n.Success && step == 4)
            {
                double done = double.Parse(n.Groups[1].Value), total = double.Parse(n.Groups[2].Value);
                if (total > 0)
                    SetProgress(step - 1, done / total);
            }
        }

        // the steps weigh differently: compiling (4) is most of the time
        static readonly double[] Weights = { 0.08, 0.10, 0.10, 0.68, 0.04 };

        void SetProgress(int finishedSteps, double fraction)
        {
            double v = 0;
            for (int i = 0; i < finishedSteps && i < Weights.Length; i++)
                v += Weights[i];
            if (finishedSteps < Weights.Length)
                v += Weights[finishedSteps] * Math.Max(0, Math.Min(1, fraction));
            progress.Value = Math.Max(progress.Value, Math.Min(progress.Maximum, (int)(v * 1000)));
        }

        void OnExited()
        {
            int code = proc.ExitCode;
            proc.Dispose();
            proc = null;
            string built = Path.Combine(baseDir, ExeName);
            string problem = null;
            if (!cancelled && code == 0 && File.Exists(built))
            {
                try { Install(); }
                catch (Exception ex) { problem = "Built, but could not put it in " + outputDir + ": " + ex.Message; }
            }
            SetRunning(false);
            if (logFile != null) { logFile.Dispose(); logFile = null; }
            string exe = Path.Combine(outputDir, ExeName);
            if (cancelled)
            {
                stepLabel.Text = "Cancelled.";
            }
            else if (problem != null)
            {
                stepLabel.Text = "The build finished, but copying failed.";
                AppendLog(problem);
                MessageBox.Show(this, problem, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            else if (code == 0 && File.Exists(exe))
            {
                progress.Value = progress.Maximum;
                stepLabel.Text = "Done: " + exe;
                AppendLog("Done: " + exe);
                launchButton.Visible = openButton.Visible = true;
                MessageBox.Show(this, "StrikeCollection.exe is ready in:\n" + outputDir, Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
            else
            {
                stepLabel.Text = "The build failed" + (step > 0 ? " at step " + step + " of " + Steps : "") + ".";
                MessageBox.Show(this, (lastError ?? "The build failed.") + "\n\nThe full log is in builder_log.txt next to builder.exe.",
                                Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        // build.bat leaves the collection in this folder: move it to the chosen one with what it
        // loads, and store the ROM paths in its settings
        void Install()
        {
            if (!string.Equals(outputDir, FullDir(baseDir), StringComparison.OrdinalIgnoreCase))
            {
                Directory.CreateDirectory(outputDir);
                string dst = Path.Combine(outputDir, ExeName);
                File.Copy(Path.Combine(baseDir, ExeName), dst, true);
                File.Delete(Path.Combine(baseDir, ExeName));
                foreach (var f in RuntimeFiles)
                {
                    string src = Path.Combine(baseDir, f);
                    if (File.Exists(src)) File.Copy(src, Path.Combine(outputDir, f), true);
                }
                foreach (var d in RuntimeFolders) CopyTree(Path.Combine(baseDir, d), Path.Combine(outputDir, d));
                AppendLog("Copied the collection to " + outputDir);
            }
            StoreRomsInIni(Path.Combine(outputDir, "strikecollection.ini"));
        }

        static void CopyTree(string from, string to)
        {
            if (!Directory.Exists(from)) return;
            Directory.CreateDirectory(to);
            foreach (var f in Directory.GetFiles(from)) File.Copy(f, Path.Combine(to, Path.GetFileName(f)), true);
            foreach (var d in Directory.GetDirectories(from)) CopyTree(d, Path.Combine(to, Path.GetFileName(d)));
        }

        // the collection reads the ROM paths from strikecollection.ini ([roms] rom_ds = ...); keep the rest
        void StoreRomsInIni(string ini)
        {
            var roms = new Dictionary<string, string>();
            foreach (var g in games)
            {
                string p = g.Box.Text.Trim().Trim('"');
                if (p.Length > 0) roms[g.Id] = Path.GetFullPath(p);
            }
            var outLines = new List<string>();
            var done = new HashSet<string>();
            if (File.Exists(ini))
                foreach (var line in File.ReadAllLines(ini))
                {
                    string t = line.TrimStart();
                    string which = null;
                    foreach (var id in roms.Keys)
                        if (Regex.IsMatch(t, "^rom_" + id + @"[\s=]")) which = id;
                    if (which != null) { outLines.Add("rom_" + which + " = " + roms[which]); done.Add(which); }
                    else outLines.Add(line);
                }
            bool header = false;
            foreach (var kv in roms)
                if (!done.Contains(kv.Key))
                {
                    if (!header) { if (outLines.Count > 0) outLines.Add(""); outLines.Add("[roms]"); header = true; }
                    outLines.Add("rom_" + kv.Key + " = " + kv.Value);
                }
            File.WriteAllText(ini, string.Join("\r\n", outLines.ToArray()) + "\r\n");
        }

        void CancelBuild()
        {
            if (proc == null)
                return;
            cancelled = true;
            try
            {
                // ends cmd.exe and everything it started (python, cmake, ninja, the compilers)
                var kill = Process.Start(new ProcessStartInfo("taskkill.exe", "/T /F /PID " + proc.Id) { UseShellExecute = false, CreateNoWindow = true });
                if (kill != null)
                    kill.WaitForExit(10000);
            }
            catch { }
        }

        void Launch()
        {
            string exe = Path.Combine(outputDir, ExeName);
            try { Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = outputDir }); }
            catch (Exception ex) { MessageBox.Show(this, ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error); }
        }

        void AppendLog(string line)
        {
            if (logFile != null)
                logFile.WriteLine(line);
            if (logBox.TextLength > 2000000)
                logBox.Text = logBox.Text.Substring(logBox.TextLength - 1000000);
            logBox.AppendText(line + Environment.NewLine);
        }

        void OnClosing(object sender, FormClosingEventArgs e)
        {
            if (proc == null)
                return;
            if (MessageBox.Show(this, "A build is running. Stop it and close?", Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes)
            {
                e.Cancel = true;
                return;
            }
            CancelBuild();
        }
    }
}
