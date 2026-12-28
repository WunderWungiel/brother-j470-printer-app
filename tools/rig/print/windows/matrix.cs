// SPDX-License-Identifier: GPL-3.0-or-later
// Prints test pages through a Windows printer queue to files. Runs in the
// Windows VM (C# 5, csc from .NET Framework 4).
//
// usage: matrix PRINTER CASES OUTDIR
//
// CASES has one job per line: NAME key=value ...
//   paper, media, res, color (1 grey, 2 colour), duplex (1|2|3), w, l:
//     public DEVMODE fields
//   q (1-4): the driver's quality; pages; mode: a pattern of genpwg.c, text or scale
//   pOFF=HEX: one DEVMODE byte at hex offset OFF
// Writes NAME.prn, NAME.dm (the settings the driver accepted) and NAME.txt
// (page geometry, request, bytes the driver changed).
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;

class Matrix {
  const string Spool = "winspool.drv", Gdi = "gdi32";
  [DllImport(Spool, CharSet = CharSet.Unicode, SetLastError = true)]
  static extern bool OpenPrinterW(string name, out IntPtr h, IntPtr defaults);
  [DllImport(Spool, CharSet = CharSet.Unicode)]
  static extern int DocumentPropertiesW(IntPtr wnd, IntPtr h, string name,
                                        byte[] output, byte[] input, int mode);
  [DllImport(Gdi, CharSet = CharSet.Unicode)]
  static extern IntPtr CreateDCW(string driver, string device, string port, byte[] dm);
  [DllImport(Gdi)] static extern bool DeleteDC(IntPtr dc);
  [DllImport(Gdi)] static extern int GetDeviceCaps(IntPtr dc, int index);
  [DllImport(Gdi, CharSet = CharSet.Unicode)]
  static extern int StartDocW(IntPtr dc, ref DocInfo info);
  [DllImport(Gdi)] static extern int StartPage(IntPtr dc);
  [DllImport(Gdi)] static extern int EndPage(IntPtr dc);
  [DllImport(Gdi)] static extern int EndDoc(IntPtr dc);
  [DllImport(Gdi)]
  static extern int StretchDIBits(IntPtr dc, int x, int y, int w, int h, int sx, int sy,
                                  int sw, int sh, byte[] bits, ref BitmapInfo bi,
                                  uint usage, uint rop);
  [DllImport(Gdi, CharSet = CharSet.Unicode)]
  static extern IntPtr CreateFontW(int height, int width, int esc, int orient, int weight,
                                   uint italic, uint underline, uint strike, uint charset,
                                   uint outPrec, uint clipPrec, uint quality, uint pitch,
                                   string face);
  [DllImport(Gdi)] static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
  [DllImport(Gdi)] static extern uint SetTextColor(IntPtr dc, uint color);
  [DllImport(Gdi)] static extern int SetBkMode(IntPtr dc, int mode);
  [DllImport(Gdi, CharSet = CharSet.Unicode)]
  static extern bool TextOutW(IntPtr dc, int x, int y, string s, int n);
  [DllImport(Gdi)] static extern int SetStretchBltMode(IntPtr dc, int mode);

  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
  struct DocInfo {
    public int cb;
    public string doc, output, type;
    public int flags;
  }

  [StructLayout(LayoutKind.Sequential)]
  struct BitmapInfo {
    public int size, w, h;
    public short planes, bpp;
    public int compression, imageSize, xppm, yppm, used, important;
  }

  const uint White = 0xffffff, SrcCopy = 0xCC0020;

  // ---- patterns: keep identical to genpwg.c ---------------------------------

  static uint Hash(int x, int y, int page) {
    unchecked {
      uint q = (uint)x * 374761393u + (uint)y * 668265263u + (uint)page * 2246822519u;
      q = (q ^ (q >> 13)) * 1274126177u;
      return q ^ (q >> 16);
    }
  }

  static uint Pat(int x, int y, int W, int H, int s, int page) {
    unchecked {
      int m = 60 * s;
      if ((x < m || x >= W - m) && (y < m || y >= H - m)) return 0;
      if (x == y) return 0;
      if (x < 20 * s || x >= W - 20 * s) return White;
      int t = y * 100 / H;
      if (t >= 10 && t < 20) {
        uint q = Hash(x / (40 * s), y / (40 * s), page);
        if ((q >> 24 & 7) == 0) return (q & 255) * 0x10101u;
        if ((q >> 24 & 31) == 9) return 0;
        return q & 0xffffff;
      }
      if (t >= 30 && t < 36) return Hash(x, y, page) & 0xffffff;
      if (t >= 45 && t < 55)
        return ((uint)(x * 255 / W) << 16) |
               ((uint)((y - 45 * H / 100) * 255 / (H / 10 + 1)) << 8) |
               (uint)((x + y) / s & 255);
      if (t >= 65 && t < 67) return 0;
      if (t >= 70 && t < 72) return (uint)(x * 255 / W) * 0x10101u;
      return White;
    }
  }

  static uint Gap(int x, int y, int W, int H, int s, int page) {
    if (y >= 700 && y < 1000 && x >= 500 && x < 3000)
      return Hash(x / 3, y / 3, page) & 0xffffff;
    if (y >= 2100 && y < 2400 && x >= 1000 && x < 4800)
      return Hash(x / 5, y / 5, page) & 0xffffff;
    if (y >= 4500 && y < 6700 && x >= 40 && x < 4000)
      return Pat(x, y - 4500, W, H / 3, s, page);
    return White;
  }

  // Tile ink just below and above the direction limits, by pass.
  static uint DTest(int x, int y) {
    int d = y / 2, q = d / 209, r = d % 209;
    if (x < 8) return 0;
    switch (q) {
    case 0: return r >= 192 ? 0x5a5affu : White;
    case 1: return r >= 192 ? 0x4a4affu : White;
    case 2: return r < 16 ? 0x5959ffu : White;
    case 3: return r >= 16 && r < 32 ? 0x5959ffu : White;
    case 4: return r >= 16 && r < 32 && x >= 4753 ? 0x4040ffu : White;
    case 5: return r >= 16 && r < 32 && x >= 4753 ? 0x808080u : White;
    case 6: return r >= 207 ? 0u : r >= 16 && r < 18 ? 0xffu : White;
    case 7: return r >= 191 && r < 207 ? 0x5353ffu : White;
    case 8: return r >= 192 && r < 208 ? 0x5353ffu : White;
    case 9: return r >= 15 && r < 31 ? 0x5353ffu : White;
    case 10: return r >= 8 && r < 24 ? 0x808080u : White;
    case 11: return r < 15 ? 0x5353ffu : White;
    case 12: return r >= 1 && r < 16 ? 0x5353ffu : White;
    case 13: return r >= 205 ? 0xffu : White;
    case 14: return r >= 191 ? 0x5a5affu : White;
    case 15: return r >= 100 && r < 150 ? 0x6e6effu : White;
    case 16: return r >= 80 ? 0x2020ffu : White;
    }
    return White;
  }

  // The same limits next to all-white bands of 172 device rows.
  static uint GapD(int x, int y) {
    int d = y / 2;
    if (x < 900 && (d == 160 || d == 700 || d == 1210 || d == 1890 || d == 2570)) return 0;
    if (d >= 352 && d < 368) return 0x4040ff;
    if (d >= 892 && d < 908) return 0x4040ff;
    if (d >= 1401 && d < 1417) return 0x5353ff;
    if (d >= 2066 && d < 2082) return 0x5555ff;
    if (d >= 2752 && d < 2766) return 0x5353ff;
    return White;
  }

  // Fine lines, checks and coarse screens of one and two pixels.
  static uint Lines(int x, int y, int W, int H) {
    if (x < 200 || x >= W - 200) return White;
    switch (y * 10 / H) {
    case 1: return x % 4 == 0 ? 0 : White;
    case 2: return y % 4 == 0 ? 0 : White;
    case 3: return (x + y) % 6 == 0 ? 0xc00000u : White;
    case 4: return ((x + y) & 1) == 0 ? 0 : White;
    case 5: return (x & 1) == 0 && (y & 1) == 0 ? 0x0000ffu : White;
    case 6: return x % 8 < 2 ? 0x808080u : 0xf0f0f0u;
    case 7: return y % 6 < 2 ? 0x208040u : White;
    case 8: return ((x >> 1) + (y >> 1) & 1) == 0 ? 0x4040ffu : 0xffff80u;
    }
    return White;
  }


  // Mode fSEED: zones of random kinds, sizes and colours.
  static uint Fz(int x, int y, int W, int H, uint seed, int page) {
    unchecked {
    int z = y * 14 / H; uint h = Hash(z * 7 + 3, (int)seed, page);
    uint kind = h % 13; int x0 = (int)((h >> 8) % (uint)(W / 2)), x1 = x0 + 1 + (int)((h >> 5) % (uint)(W - x0));
    if ((h >> 28) < 3) x1 = x0 + 1 + (int)(h >> 20 & 63);
    if ((h >> 28) == 5) { x0 = 0; x1 = W; }
    if (x1 > W) x1 = W;
    if (x < x0 || x >= x1) return 0xffffffu;
    uint c1 = Hash(z, page, (int)seed + 1) & 0xffffffu; int yy = y - z * H / 14, zh = H / 14 + 1;
    switch (kind) {
    case 0: case 1: return 0xffffffu;
    case 2: return c1;
    case 3: return ((uint)((x - x0) * 255 / (x1 - x0)) << 16) | ((uint)(yy * 255 / zh) << 8) | (c1 & 255);
    case 4: return Hash(x, y, (int)seed + page) & 0xffffffu;
    case 5: return Hash(x / 23, y / 17, (int)seed + page) & 0xffffffu;
    case 6: { uint k = Hash(x / 9, y / 9, (int)seed) & 7; return k == 0 ? 0x000000u : k == 1 ? 0xff0000u : k == 2 ? 0x00ff00u : k == 3 ? 0x0000ffu : 0xffffffu; }
    case 7: return 0xffffffu - (Hash(x / 11, y / 11, (int)seed) & 0x030303u);
    case 8: return (Hash(x / 5, y / 7, (int)seed) & 3) == 0 ? 0x000000u : 0xffffffu;
    case 9: return (uint)((yy * 256 / zh) & 255) * 0x010101u;
    case 10: return (x + y * 3) % 11 < 2 ? c1 : 0xffffffu;
    case 11: return yy > zh / 3 && yy < zh / 3 + 5 ? (c1 & 0x3f3f3fu) : 0xffffffu;
    default: { uint a = (uint)((x - x0) * 255 / (x1 - x0)); return ((c1 >> 16 & 255) * a / 255) << 16 | ((c1 >> 8 & 255) * a / 255) << 8 | (255 - a); }
    }
    }
  }

  static uint Pixel(string mode, int x, int y, int W, int H, int s, int page) {
    // xRRGGBB: pat with this first pixel, which colour enhancement measures.
    if (mode[0] == 'x' && x == 0 && y == 0) return Convert.ToUInt32(mode.Substring(1), 16);
    if (mode[0] == 'f') return Fz(x, y, W, H, uint.Parse(mode.Substring(1)), page);
    switch (mode) {
    case "gap": return Gap(x, y, W, H, s, page);
    case "dtest": return DTest(x, y);
    case "gapd": return GapD(x, y);
    case "lines": return Lines(x, y, W, H);
    default: return Pat(x, y, W, H, s, page);
    }
  }

  // ---- pages ----------------------------------------------------------------

  static BitmapInfo Rgb24(int w, int h) {
    return new BitmapInfo { size = 40, w = w, h = -h, planes = 1, bpp = 24 };
  }

  static void DrawPattern(IntPtr dc, string mode, int W, int H, int dpi, int page) {
    int stride = (W * 3 + 3) & ~3, s = Math.Max(1, dpi / 150);
    var b = new byte[stride * H];
    Parallel.For(0, H, y => {
      int o = y * stride;
      for (int x = 0; x < W; x++) {
        uint c = Pixel(mode, x, y, W, H, s, page);
        b[o++] = (byte)c;
        b[o++] = (byte)(c >> 8);
        b[o++] = (byte)(c >> 16);
      }
    });
    var bi = Rgb24(W, H);
    StretchDIBits(dc, 0, 0, W, H, 0, 0, W, H, b, ref bi, 0, SrcCopy);
  }

  static void DrawText(IntPtr dc, int dpi) {
    uint[] colors = { 0, 0, 0, 0xff, 0xff0000, 0x808080 };
    int y = dpi / 2, n = 0;
    SetBkMode(dc, 1);
    foreach (var face in new[] { "Arial", "Times New Roman", "Courier New" })
      foreach (int pt in new[] { 6, 8, 10, 12, 24 }) {
        IntPtr font = CreateFontW(-pt * dpi / 72, 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 0, 0, face);
        IntPtr old = SelectObject(dc, font);
        SetTextColor(dc, colors[n++ % 6]);
        string t = "The quick brown fox 0123456789 " + face + " " + pt;
        TextOutW(dc, dpi / 2, y, t, t.Length);
        y += pt * dpi / 72 * 3 / 2;
        SelectObject(dc, old);
      }
  }

  static void DrawScaled(IntPtr dc, int dpi) {
    const int W = 300, H = 200;
    var b = new byte[W * 3 * H];
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        uint c = y < 100 ? ((uint)(x * 255 / W) << 16 | (uint)(y * 255 / 100) << 8 | 128)
                         : ((x / 10 + y / 10) % 2 == 0 ? 0u : White);
        int o = (y * W + x) * 3;
        b[o] = (byte)c;
        b[o + 1] = (byte)(c >> 8);
        b[o + 2] = (byte)(c >> 16);
      }
    var bi = Rgb24(W, H);
    int top = dpi / 2;
    foreach (int stretch in new[] { 3, 4 }) {
      SetStretchBltMode(dc, stretch);
      StretchDIBits(dc, dpi / 2, top, W * 5 * dpi / 600 + 7, H * 5 * dpi / 600 + 3, 0, 0, W, H,
                    b, ref bi, 0, SrcCopy);
      top += dpi * 2;
    }
  }

  // ---- jobs -----------------------------------------------------------------

  static int Number(string v) {
    int n = 0;
    if (v.StartsWith("0x")) return Convert.ToInt32(v, 16);
    int.TryParse(v, out n);
    return n;
  }

  static void Put16(byte[] d, int at, int v) {
    d[at] = (byte)v;
    d[at + 1] = (byte)(v >> 8);
  }

  static void Run(IntPtr printer, string name, byte[] def, string line, string dir) {
    var fields = line.Split(' ');
    var dm = (byte[])def.Clone();
    int flags = BitConverter.ToInt32(dm, 72), pages = 1;
    string mode = "pat";
    for (int i = 1; i < fields.Length; i++) {
      var kv = fields[i].Split('=');
      int v = Number(kv[1]);
      switch (kv[0]) {
      case "paper": Put16(dm, 78, v); break;
      case "l": Put16(dm, 80, v); flags |= 4; break;
      case "w": Put16(dm, 82, v); flags |= 8; break;
      case "res": Put16(dm, 90, v); Put16(dm, 96, v); break;
      case "color": Put16(dm, 92, v); break;
      case "duplex": Put16(dm, 94, v); break;
      case "media": Put16(dm, 196, v); flags |= 0x2000000; break;
      case "q": Put16(dm, 0x170, v); break;
      case "pages": pages = v; break;
      case "mode": mode = kv[1]; break;
      default:
        dm[Convert.ToInt32(kv[0].Substring(1), 16)] = Convert.ToByte(kv[1], 16);
        break;
      }
    }
    Array.Copy(BitConverter.GetBytes(flags), 0, dm, 72, 4);
    // The driver rejects private settings whose checksum (at 0xe4) is stale.
    uint sum = BitConverter.ToUInt32(dm, 0xe4);
    for (int i = 0xe8; i + 4 <= dm.Length; i += 4)
      unchecked { sum -= BitConverter.ToUInt32(dm, i) - BitConverter.ToUInt32(def, i); }
    Array.Copy(BitConverter.GetBytes(sum), 0, dm, 0xe4, 4);

    var ok = new byte[dm.Length];
    DocumentPropertiesW(IntPtr.Zero, printer, name, ok, dm, 10);
    string path = Path.Combine(dir, fields[0]);
    File.WriteAllBytes(path + ".dm", ok);
    var adjusted = new StringBuilder();
    for (int i = 0xe8; i < dm.Length; i++)
      if (dm[i] != def[i] && ok[i] != dm[i]) { adjusted.Append(" LOST"); break; }
    for (int i = 68; i < dm.Length; i++)
      if (dm[i] != ok[i])
        adjusted.Append(" " + i.ToString("x") + ":" + dm[i].ToString("x2") + ">" +
                        ok[i].ToString("x2"));

    IntPtr dc = CreateDCW("WINSPOOL", name, null, ok);
    int W = GetDeviceCaps(dc, 8), H = GetDeviceCaps(dc, 10), dpi = GetDeviceCaps(dc, 88);
    File.WriteAllText(path + ".txt", string.Format(
        "W={0} H={1} dpi={2}x{3} phys={4}x{5} off={6},{7} mode={8} pages={9}\n" +
        "request={10}\nadjusted={11}",
        W, H, dpi, GetDeviceCaps(dc, 90), GetDeviceCaps(dc, 110), GetDeviceCaps(dc, 111),
        GetDeviceCaps(dc, 112), GetDeviceCaps(dc, 113), mode, pages, line, adjusted));
    File.Delete(path + ".prn");
    var info = new DocInfo {
      cb = Marshal.SizeOf(typeof(DocInfo)), doc = "brj", output = path + ".prn"
    };
    int job = StartDocW(dc, ref info);
    for (int p = 1; p <= pages; p++) {
      StartPage(dc);
      if (mode == "text") DrawText(dc, dpi);
      else if (mode == "scale") DrawScaled(dc, dpi);
      else if (mode != "blank2" || p != 2) DrawPattern(dc, mode, W, H, dpi, p);
      EndPage(dc);
    }
    int end = EndDoc(dc);
    DeleteDC(dc);
    Console.WriteLine(fields[0] + " job=" + job + " end=" + end + " " + W + "x" + H + "@" + dpi +
                      (adjusted.Length > 0 ? " adj" + adjusted : ""));
  }

  static void Main(string[] args) {
    IntPtr printer;
    OpenPrinterW(args[0], out printer, IntPtr.Zero);
    int n = DocumentPropertiesW(IntPtr.Zero, printer, args[0], null, null, 0);
    var def = new byte[n];
    DocumentPropertiesW(IntPtr.Zero, printer, args[0], def, null, 2);
    foreach (var raw in File.ReadAllLines(args[1])) {
      string line = raw.Trim();
      if (line == "") continue;
      try {
        Run(printer, args[0], def, line, args[2]);
      } catch (Exception e) {
        Console.WriteLine(line.Split(' ')[0] + " FAILED " + e.Message);
      }
    }
  }
}
