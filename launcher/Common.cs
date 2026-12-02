// Common.cs -- shared by Tapped Out.exe (Play.cs) and Tapped Out Settings.exe (Settings.cs) (2026-12-01).
// C# 5 (the compiler built into Windows, .NET Framework 4.x): no string interpolation, no ?. operator.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;

static class Port
{
    // The folder holding play.ps1: "app" beside the exe in a package, the exe's own folder in the dev tree.
    public static string AppDir()
    {
        string exeDir = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
        foreach (string d in new[] { Path.Combine(exeDir, "app"), exeDir, Path.GetDirectoryName(exeDir) })
            if (d != null && File.Exists(Path.Combine(d, "play.ps1"))) return d;
        return null;
    }

    // "Key = value" lines, # comments; the same reading as play.ps1 and profiles.ps1.
    public static Dictionary<string, string> ReadIni(string path)
    {
        var d = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (!File.Exists(path)) return d;
        foreach (string raw in File.ReadAllLines(path))
        {
            string t = raw.Trim();
            if (t.Length == 0 || t.StartsWith("#")) continue;
            int i = t.IndexOf('=');
            if (i > 0) d[t.Substring(0, i).Trim()] = t.Substring(i + 1).Trim();
        }
        return d;
    }

    public static string CurrentProfile(string app)
    {
        string f = Path.Combine(app, "profiles", "current.txt");
        string id = File.Exists(f) ? File.ReadAllText(f).Trim() : "";
        if (id.Length == 0 || !File.Exists(Path.Combine(app, "profiles", id + ".ini")))
        {
            var all = Profiles(app);
            id = all.Count > 0 ? all[0] : "";
        }
        return id;
    }

    public static List<string> Profiles(string app)
    {
        string dir = Path.Combine(app, "profiles");
        if (!Directory.Exists(dir)) return new List<string>();
        return Directory.GetFiles(dir, "*.ini").Select(p => Path.GetFileNameWithoutExtension(p)).OrderBy(s => s).ToList();
    }

    // The log the current profile writes (play.ps1: Log key, default _play.log).
    public static string LogPath(string app)
    {
        var p = ReadIni(Path.Combine(app, "profiles", CurrentProfile(app) + ".ini"));
        string log;
        if (!p.TryGetValue("Log", out log) || log.Length == 0) log = "_play.log";
        return Path.Combine(app, log);
    }

    // A game started from this folder (its stable\arc_boot.exe) that is still running.
    public static bool GameRunning(string app)
    {
        string exe = Path.Combine(app, "stable", "arc_boot.exe");
        foreach (var p in Process.GetProcessesByName("arc_boot"))
        {
            try { if (string.Equals(p.MainModule.FileName, exe, StringComparison.OrdinalIgnoreCase)) return true; }
            catch (Exception) { }
        }
        return false;
    }

    public static void ShowInExplorer(string path)
    {
        if (File.Exists(path)) Process.Start("explorer.exe", "/select,\"" + path + "\"");
        else Process.Start("explorer.exe", "\"" + Path.GetDirectoryName(path) + "\"");
    }
}
