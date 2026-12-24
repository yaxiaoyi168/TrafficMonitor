param([string]$RepositoryRoot = (Split-Path -Parent $PSScriptRoot))

$ErrorActionPreference = 'Stop'
$resource = Get-Content -Raw -Encoding Unicode -LiteralPath (Join-Path $RepositoryRoot 'TrafficMonitor/TrafficMonitor.rc')
$dialog = [regex]::Match($resource, '(?s)IDD_APP_TRAFFIC_DIALOG DIALOGEX.*?\r?\nEND').Value
$control = [regex]::Match($dialog, '"SysListView32",([^\r\n]+)').Groups[1].Value
if (!$control) { throw 'Application traffic list resource was not found.' }

# Evaluate the real dialog style rather than a copied fixture.
$styleText = ($control -split ',')[0] -replace '/\*.*?\*/', ''
$styles = @{
    LVS_REPORT = 0x0001; LVS_ALIGNLEFT = 0x0800; LVS_NOCOLUMNHEADER = 0x4000
    LVS_SINGLESEL = 0x0004; LVS_SHAREIMAGELISTS = 0x0040
    LVS_OWNERDRAWFIXED = 0x0400; LVS_SORTASCENDING = 0x0010; LVS_SORTDESCENDING = 0x0020
    WS_BORDER = 0x00800000; WS_TABSTOP = 0x00010000
}
$style = 0
foreach ($token in ($styleText -split '\|')) {
    $token = $token.Trim()
    if ($styles.ContainsKey($token)) { $style = $style -bor $styles[$token] }
    elseif ($token -match '^0x[0-9a-fA-F]+$') { $style = $style -bor [Convert]::ToInt32($token.Substring(2), 16) }
    else { throw "Unknown style: $token" }
}

Add-Type -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @"
using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public sealed class TrafficListProbe : Form
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr CreateWindowEx(int exStyle, string cls, string text, int style,
        int x, int y, int width, int height, IntPtr parent, IntPtr menu, IntPtr instance, IntPtr param);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")]
    static extern IntPtr Send(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")]
    static extern IntPtr SendItem(IntPtr hwnd, int message, IntPtr wParam, ref Item item);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")]
    static extern IntPtr SendColumn(IntPtr hwnd, int message, IntPtr wParam, ref Column column);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")]
    static extern IntPtr SendRect(IntPtr hwnd, int message, IntPtr wParam, ref Rect rect);
    [DllImport("user32.dll")] static extern bool UpdateWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool InvalidateRect(IntPtr hwnd, IntPtr rect, bool erase);
    [DllImport("comctl32.dll")] static extern bool InitCommonControlsEx(ref CommonControls controls);
    [StructLayout(LayoutKind.Sequential)] struct CommonControls { public int size, classes; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Item { public uint mask; public int index, subItem; public uint state, stateMask; public string text; public int textMax, image; public IntPtr data; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Column { public uint mask; public int format, width; public string text; public int textMax, subItem, image, order; }
    [StructLayout(LayoutKind.Sequential)] struct Rect { public int left, top, right, bottom; }
    int drawCount;
    protected override void WndProc(ref Message message)
    {
        if (message.Msg == 0x002B) { ++drawCount; message.Result = new IntPtr(1); return; }
        base.WndProc(ref message);
    }
    public static string Run(int styles, int rowHeight, bool reserveHeight)
    {
        var controls = new CommonControls { size = Marshal.SizeOf(typeof(CommonControls)), classes = 1 };
        if (!InitCommonControlsEx(ref controls)) throw new Exception("InitCommonControlsEx failed");
        using (var form = new TrafficListProbe())
        using (var rows = new ImageList())
        {
            form.FormBorderStyle = FormBorderStyle.None;
            form.ShowInTaskbar = false;
            form.StartPosition = FormStartPosition.Manual;
            form.Location = new Point(-20000, -20000);
            form.ClientSize = new Size(560, 240);
            var list = CreateWindowEx(0, "SysListView32", "", styles | 0x50000000,
                0, 0, 560, 240, form.Handle, new IntPtr(123), IntPtr.Zero, IntPtr.Zero);
            if (list == IntPtr.Zero) throw new Exception("CreateWindowEx failed");
            if (reserveHeight)
            {
                rows.ImageSize = new Size(1, rowHeight);
                Send(list, 0x1003, new IntPtr(1), rows.Handle);
            }
            var column = new Column { mask = 2, width = 540 };
            SendColumn(list, 0x1061, IntPtr.Zero, ref column);
            bool reordered = false;
            for (int i = 0; i < 5; ++i)
            {
                var item = new Item { mask = 1, index = i, text = "application" + i + ".exe" };
                if (SendItem(list, 0x104D, IntPtr.Zero, ref item).ToInt64() != i)
                    reordered = true;
            }
            form.Show();
            Application.DoEvents();
            InvalidateRect(list, IntPtr.Zero, true);
            UpdateWindow(list);
            using (var bitmap = new Bitmap(560, 240))
            using (var graphics = Graphics.FromImage(bitmap))
            {
                var dc = graphics.GetHdc();
                try { Send(list, 0x0318, dc, new IntPtr(4)); }
                finally { graphics.ReleaseHdc(dc); }
            }
            var rect = new Rect();
            SendRect(list, 0x100E, IntPtr.Zero, ref rect);
            if (form.drawCount == 0)
                throw new Exception("FAIL: populated list never sends WM_DRAWITEM; application names and bars cannot render. style=0x" + styles.ToString("X"));
            if (rect.bottom - rect.top < rowHeight)
                throw new Exception("FAIL: row is shorter than its drawing layout.");
            if (reordered) throw new Exception("FAIL: List silently reordered application rows");
            return "PASS: native ListView sends WM_DRAWITEM (" + form.drawCount + "), row height=" + (rect.bottom - rect.top) + ", insertion order preserved.";
        }
    }
}
"@

function Assert-Rejected([int]$Styles, [bool]$ReserveHeight, [string]$Expected) {
    try { [TrafficListProbe]::Run($Styles, 64, $ReserveHeight) }
    catch {
        if ($_.Exception.InnerException.Message -notmatch $Expected) { throw }
        Write-Output "PASS: negative control rejected ($Expected)."
        return
    }
    throw 'Regression test failed to detect the deliberately broken configuration.'
}

Assert-Rejected (($style -band (-bnot 0x0400)) -bor 0x0020) $true 'never sends WM_DRAWITEM'
Assert-Rejected $style $false 'row is shorter'
foreach ($height in @(64, 96, 128, 192)) {
    [TrafficListProbe]::Run($style, $height, $true)
}
