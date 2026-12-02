// Play.cs -- Tapped Out.exe: starts the game with no console window (2026-12-01).
// It runs app\play.ps1 (the server profile, settings.ini, the environment and run-tsto.bat, all unchanged) in a
// hidden console, waits, and if the game ended with an error shows a box that can open the log. Everything the game
// prints still goes to the profile's log file; play.ps1's own lines go to _launcher.log beside it.
using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows.Forms;

static class Play
{
    [STAThread]
    static int Main(string[] args)
    {
        Application.EnableVisualStyles();
        string app = Port.AppDir();
        if (app == null)
        {
            MessageBox.Show("The game's files were not found (no app\\play.ps1 beside this program).\n\n" +
                "Keep Tapped Out.exe in the folder it came in.", "The Simpsons: Tapped Out: Clicked On",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
        if (Port.GameRunning(app))
        {
            MessageBox.Show("The game is already running.", "The Simpsons: Tapped Out: Clicked On",
                MessageBoxButtons.OK, MessageBoxIcon.Information);
            return 0;
        }

        string launcherLog = Path.Combine(app, "_launcher.log");
        var psi = new ProcessStartInfo("powershell.exe",
            "-NoProfile -ExecutionPolicy Bypass -File \"" + Path.Combine(app, "play.ps1") + "\" " +
            string.Join(" ", args.Select(a => "\"" + a + "\"")));
        psi.UseShellExecute = false;
        psi.CreateNoWindow = true;  // the console exists (cmd and the game inherit it) but is never shown
        psi.WorkingDirectory = app;
        psi.RedirectStandardOutput = true;
        psi.RedirectStandardError = true;
        var text = new StringBuilder();
        int code;
        try
        {
            using (var p = new Process())
            {
                p.StartInfo = psi;
                p.OutputDataReceived += (s, e) => { if (e.Data != null) lock (text) text.AppendLine(e.Data); };
                p.ErrorDataReceived += (s, e) => { if (e.Data != null) lock (text) text.AppendLine(e.Data); };
                p.Start();
                p.BeginOutputReadLine();
                p.BeginErrorReadLine();
                p.WaitForExit();
                code = p.ExitCode;
            }
        }
        catch (Exception ex)
        {
            MessageBox.Show("Could not start PowerShell: " + ex.Message, "The Simpsons: Tapped Out: Clicked On",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
        string said;
        lock (text) said = text.ToString();
        try { File.WriteAllText(launcherLog, DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + " exit " + code + "\r\n" + said); }
        catch (Exception) { }
        if (code == 0) return 0;

        // Something went wrong: say what, briefly, and offer the log.
        string[] lines = said.Split(new[] { "\r\n", "\n" }, StringSplitOptions.RemoveEmptyEntries);
        string tail = string.Join("\n", lines.Skip(Math.Max(0, lines.Length - 8)));
        string log = Port.LogPath(app);
        var answer = MessageBox.Show(
            "The game stopped with an error (code " + code + ").\n\n" + tail +
            "\n\nOpen the folder with the log file? (" + Path.GetFileName(log) + ")",
            "The Simpsons: Tapped Out: Clicked On", MessageBoxButtons.YesNo, MessageBoxIcon.Warning);
        if (answer == DialogResult.Yes) Port.ShowInExplorer(File.Exists(log) ? log : launcherLog);
        return code;
    }
}
