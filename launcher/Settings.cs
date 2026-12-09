// Settings.cs -- Tapped Out Settings.exe: the server and the port's settings, in a window (2026-12-01).
// Writes app\profiles\current.txt (which server profile play.ps1 plays) and app\settings.ini (Key = value lines; the
// file's comments and any other keys are kept). "Save and play" starts Tapped Out.exe beside it.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Windows.Forms;

static class SettingsApp
{
    [STAThread]
    static int Main()
    {
        Application.EnableVisualStyles();
        string app = Port.AppDir();
        if (app == null)
        {
            MessageBox.Show("The game's files were not found (no app\\play.ps1 beside this program).",
                "The Simpsons: Tapped Out: Untapped - settings", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
        Application.Run(new SettingsForm(app));
        return 0;
    }
}

class SettingsForm : Form
{
    readonly string app;
    readonly List<string> ids;
    readonly ComboBox server = new ComboBox();
    readonly LinkLabel serverInfo = new LinkLabel();
    readonly CheckBox shrink = new CheckBox();
    readonly ComboBox font = new ComboBox();
    readonly Label status = new Label();
    static readonly string[] FontValues = { "helvetica", "game", "server" };

    public SettingsForm(string app)
    {
        this.app = app;
        ids = Port.Profiles(app);
        Text = "The Simpsons: Tapped Out: Untapped - settings";
        try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }
        Font = new Font("Segoe UI", 10f);
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(500, 330);

        int y = 14;
        AddLabel("Server", 14, y);
        server.SetBounds(150, y - 3, 336, 28);
        server.DropDownStyle = ComboBoxStyle.DropDownList;
        foreach (string id in ids)
        {
            var p = Port.ReadIni(Path.Combine(app, "profiles", id + ".ini"));
            string name;
            server.Items.Add(p.TryGetValue("Name", out name) && name.Length > 0 ? name : id);
        }
        Controls.Add(server);
        y += 34;
        serverInfo.SetBounds(150, y, 336, 58);
        serverInfo.ForeColor = Color.DimGray;
        Controls.Add(serverInfo);
        serverInfo.LinkClicked += (s, e) => { string u = e.Link.LinkData as string; if (u != null) Process.Start(u); };
        server.SelectedIndexChanged += (s, e) => ShowServerInfo();

        y += 66;
        shrink.Text = "Icons over buildings and characters shrink as you zoom out";
        shrink.SetBounds(14, y, 472, 26);
        Controls.Add(shrink);

        y += 40;
        AddLabel("Font", 14, y);
        font.SetBounds(150, y - 3, 336, 28);
        font.DropDownStyle = ComboBoxStyle.DropDownList;
        font.Items.AddRange(new object[] { "Helvetica (plain)", "Game font (cartoon)", "Whatever the server asks for" });
        Controls.Add(font);

        y += 46;
        status.SetBounds(14, y, 472, 24);
        status.ForeColor = Color.DimGray;
        Controls.Add(status);

        var play = AddButton("Save and play", 14, 280, 140);
        var save = AddButton("Save", 162, 280, 90);
        var log = AddButton("Show log", 260, 280, 110);
        var close = AddButton("Close", 386, 280, 100);
        play.Click += (s, e) => { if (Save()) { StartGame(); Close(); } };
        save.Click += (s, e) => Save();
        log.Click += (s, e) => Port.ShowInExplorer(Port.LogPath(app));
        close.Click += (s, e) => Close();
        AcceptButton = play;
        CancelButton = close;

        LoadValues();
    }

    void AddLabel(string text, int x, int y)
    {
        var l = new Label();
        l.Text = text;
        l.SetBounds(x, y, 130, 24);
        Controls.Add(l);
    }

    Button AddButton(string text, int x, int y, int w)
    {
        var b = new Button();
        b.Text = text;
        b.SetBounds(x, y, w, 34);
        Controls.Add(b);
        return b;
    }

    string SettingsPath { get { return Path.Combine(app, "settings.ini"); } }
    string DefaultsPath { get { return Path.Combine(app, "settings-default.ini"); } }

    void ShowServerInfo()
    {
        if (server.SelectedIndex < 0) return;
        var p = Port.ReadIni(Path.Combine(app, "profiles", ids[server.SelectedIndex] + ".ini"));
        string d, url;
        p.TryGetValue("Description", out d);
        // A profile's Website (for people) wins over its Server (where the game connects, not a page to visit).
        if (!p.TryGetValue("Website", out url) || url.Length == 0) p.TryGetValue("Server", out url);
        serverInfo.Text = (d ?? "") + (string.IsNullOrEmpty(url) ? "" : "\n" + url);
        serverInfo.Links.Clear();
        // Only a web address is a link (the local server's address is not a page).
        if (!string.IsNullOrEmpty(url) && url.StartsWith("https://"))
            serverInfo.Links.Add(serverInfo.Text.Length - url.Length, url.Length, url);
    }

    void LoadValues()
    {
        int i = ids.IndexOf(Port.CurrentProfile(app));
        server.SelectedIndex = i >= 0 ? i : (ids.Count > 0 ? 0 : -1);
        server.Enabled = ids.Count > 1;
        ShowServerInfo();
        var s = Port.ReadIni(File.Exists(SettingsPath) ? SettingsPath : DefaultsPath);
        string v;
        shrink.Checked = !(s.TryGetValue("ShrinkIndicatorsWithZoom", out v) && v.Equals("no", StringComparison.OrdinalIgnoreCase));
        int f = 2;
        if (s.TryGetValue("Font", out v)) { int k = Array.IndexOf(FontValues, v.ToLowerInvariant()); if (k >= 0) f = k; }
        font.SelectedIndex = f;
        status.Text = "Changes apply the next time the game starts.";
    }

    bool Save()
    {
        if (Port.GameRunning(app)) status.Text = "Saved. The game is running: close it and start it again to use them.";
        try
        {
            if (server.SelectedIndex >= 0)
                File.WriteAllText(Path.Combine(app, "profiles", "current.txt"), ids[server.SelectedIndex] + "\r\n");
            // No settings.ini yet (nothing played so far): start from the shipped defaults, as play.ps1 does.
            string from = File.Exists(SettingsPath) ? SettingsPath : DefaultsPath;
            var lines = File.Exists(from) ? File.ReadAllLines(from).ToList() : new List<string>();
            // custom (the F1 panel's Customize, by icon group) is kept while the box stays ticked.
            bool custom = lines.Any(l => System.Text.RegularExpressions.Regex.IsMatch(l, @"^\s*ShrinkIndicatorsWithZoom\s*=\s*custom\s*$", System.Text.RegularExpressions.RegexOptions.IgnoreCase));
            SetKey(lines, "ShrinkIndicatorsWithZoom", shrink.Checked ? (custom ? "custom" : "yes") : "no");
            SetKey(lines, "Font", FontValues[Math.Max(0, font.SelectedIndex)]);
            File.WriteAllLines(SettingsPath, lines);
        }
        catch (Exception ex)
        {
            MessageBox.Show("Could not save: " + ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return false;
        }
        if (!Port.GameRunning(app)) status.Text = "Saved " + DateTime.Now.ToString("HH:mm:ss") + ".";
        return true;
    }

    // Replace the first "Key = ..." line (not a comment), or add one at the end.
    static void SetKey(List<string> lines, string key, string value)
    {
        for (int i = 0; i < lines.Count; i++)
        {
            string t = lines[i].Trim();
            if (t.StartsWith("#")) continue;
            int eq = t.IndexOf('=');
            if (eq > 0 && t.Substring(0, eq).Trim().Equals(key, StringComparison.OrdinalIgnoreCase))
            {
                lines[i] = key + " = " + value;
                return;
            }
        }
        lines.Add(key + " = " + value);
    }

    void StartGame()
    {
        string exe = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Tapped Out.exe");
        if (!File.Exists(exe))
        {
            MessageBox.Show("Tapped Out.exe is not beside this program.", Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return;
        }
        Process.Start(new ProcessStartInfo(exe) { UseShellExecute = true, WorkingDirectory = AppDomain.CurrentDomain.BaseDirectory });
    }
}
