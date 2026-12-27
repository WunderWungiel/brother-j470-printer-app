// SPDX-License-Identifier: GPL-3.0-or-later
// Framework csc /unsafe /platform:x86 twainscan.cs
// twainscan [OUTPUT_PREFIX [hex-capability=integer | layout=LEFT,TOP,RIGHT,BOTTOM ...]]
// The layout is in 1/1000 inch.
using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

unsafe class TwainScan {
    [StructLayout(LayoutKind.Sequential, Pack=2)]
    struct Identity {
        public uint id;
        public ushort major, minor, language, country;
        public fixed byte info[34];
        public ushort protocolMajor, protocolMinor;
        public uint groups;
        public fixed byte manufacturer[34], family[34], name[34];
    }
    [StructLayout(LayoutKind.Sequential, Pack=2)]
    struct Capability { public ushort id, container; public IntPtr handle; }
    [StructLayout(LayoutKind.Sequential, Pack=2)]
    struct UI { public ushort show, modal; public IntPtr parent; }
    [StructLayout(LayoutKind.Sequential, Pack=2)]
    struct Event { public IntPtr message; public ushort twMessage; }
    struct Msg { public IntPtr hwnd; public uint id, w, l, time; public int x, y; public uint extra; }

    [DllImport("twain_32.dll", EntryPoint="#1")]
    static extern ushort Entry(Identity* app, Identity* ds, uint group, ushort dat, ushort msg, void* data);
    [DllImport("kernel32")] static extern IntPtr GlobalAlloc(uint flags, uint bytes);
    [DllImport("kernel32")] static extern IntPtr GlobalLock(IntPtr h);
    [DllImport("kernel32")] static extern bool GlobalUnlock(IntPtr h);
    [DllImport("kernel32")] static extern IntPtr GlobalFree(IntPtr h);
    [DllImport("kernel32")] static extern uint GlobalSize(IntPtr h);
    [DllImport("user32")] static extern int GetMessage(out Msg m, IntPtr h, uint first, uint last);
    [DllImport("user32")] static extern bool TranslateMessage(ref Msg m);
    [DllImport("user32")] static extern IntPtr DispatchMessage(ref Msg m);

    static void Check(ushort rc) {
        if (rc != 0) throw new Exception("TWRC " + rc);
    }
    static byte[] Copy(IntPtr handle) {
        byte[] bytes = new byte[GlobalSize(handle)];
        IntPtr p = GlobalLock(handle);
        if (p == IntPtr.Zero) throw new Exception("GlobalLock");
        try { Marshal.Copy(p, bytes, 0, bytes.Length); }
        finally { GlobalUnlock(handle); }
        return bytes;
    }
    static void Dump(Identity* app, Identity* ds, ushort msg, string stage) {
        foreach (ushort id in new ushort[]{1,0x1002,0x101,0x103,0x1101,0x1103,0x1118,0x1119}) {
            Capability cap = new Capability {id=id};
            int rc = Entry(app,ds,1,1,msg,&cap);
            Console.Write("{0} {1:X4} rc={2} container={3} ", stage,id,rc,cap.container);
            if (rc == 0) {
                try { Console.Write(BitConverter.ToString(Copy(cap.handle))); }
                finally { GlobalFree(cap.handle); }
            }
            Console.WriteLine();
        }
    }
    static int Fix(int thousandths) { // TW_FIX32 is 16.16 with the whole part first
        long v = (long)Math.Round(thousandths * 65536 / 1000.0);
        return (int)((v >> 16 & 0xffff) | (v & 0xffff) << 16);
    }
    static void Layout(Identity* app, Identity* ds, string value) {
        string[] sides = value.Split(',');
        int* layout = stackalloc int[7];
        for (int i=0; i<4; ++i) layout[i] = Fix(int.Parse(sides[i]));
        layout[4] = layout[5] = layout[6] = 1;
        ushort rc = Entry(app,ds,2,0x102,6,layout);
        Console.WriteLine("requested layout {0} rc={1}",value,rc);
        if (rc != 2) Check(rc);
    }
    static void DumpLayout(Identity* app, Identity* ds, string stage) {
        int* layout = stackalloc int[7];
        ushort rc = Entry(app,ds,2,0x102,1,layout);
        Console.Write("{0} layout rc={1}",stage,rc);
        for (int i=0; i<4; ++i)
            Console.Write(" {0:F5}",(short)layout[i] + (ushort)(layout[i] >> 16) / 65536.0);
        Console.WriteLine();
    }
    static void Set(Identity* app, Identity* ds, string setting) {
        string[] pair = setting.Split('=');
        ushort id = Convert.ToUInt16(pair[0],16);
        ushort type = (ushort)(id == 1 ? 1 : id == 0x1002 ? 6 : id >= 0x1100 ? 7 : 4);
        Capability cap = new Capability {id=id, container=5, handle=GlobalAlloc(0x42,6)};
        try {
            IntPtr p = GlobalLock(cap.handle);
            Marshal.WriteInt16(p,(short)type);
            Marshal.WriteInt16(p,2,short.Parse(pair[1]));
            GlobalUnlock(cap.handle);
            ushort rc = Entry(app,ds,1,1,6,&cap);
            Console.WriteLine("requested {0} rc={1}",setting,rc);
            if (rc != 2) Check(rc); // CHECKSTATUS may coerce the value
        } finally { GlobalFree(cap.handle); }
    }

    static void Transfer(Identity* app, Identity* ds, IntPtr parent, string prefix) {
        UI ui = new UI {parent=parent};
        Check(Entry(app,ds,1,9,0x502,&ui));
        try {
            Msg m;
            while (GetMessage(out m,IntPtr.Zero,0,0) > 0) {
                Event evt = new Event {message=(IntPtr)(&m)};
                ushort rc = Entry(app,ds,1,2,0x601,&evt);
                if (rc == 5) { TranslateMessage(ref m); DispatchMessage(ref m); }
                else if (rc != 4) Check(rc);
                if (evt.twMessage == 0x102 || evt.twMessage == 0x103) break;
                if (evt.twMessage != 0x101) continue;
                int page = 0;
                long pending;
                do {
                    IntPtr dib = IntPtr.Zero;
                    rc = Entry(app,ds,2,0x104,1,&dib);
                    if (rc != 6) throw new Exception("native transfer TWRC " + rc);
                    try {
                        using (FileStream f = File.Open(prefix + "-" + (++page) + ".dib",FileMode.CreateNew)) {
                            byte[] data = Copy(dib);
                            f.Write(data,0,data.Length);
                        }
                    } finally { GlobalFree(dib); }
                    pending = 0;
                    Check(Entry(app,ds,1,5,0x701,&pending));
                    Console.WriteLine("page {0} pending {1}",page,(ushort)pending);
                } while ((ushort)pending != 0);
                return;
            }
            throw new Exception("closed before transfer");
        } finally { Entry(app,ds,1,9,0x501,&ui); }
    }

    static void Run(string[] args, IntPtr parent) {
        if (IntPtr.Size != 4) throw new Exception("requires x86");
        Identity app = new Identity {major=1, protocolMajor=1, protocolMinor=9, groups=3};
        Marshal.Copy(Encoding.ASCII.GetBytes("BRJ scan rig"),0,(IntPtr)app.name,12);
        Identity ds = new Identity();
        Check(Entry(&app,null,1,4,0x301,&parent));
        try {
            ushort msg = 4;
            while (true) {
                Check(Entry(&app,null,1,3,msg,&ds));
                string name = Marshal.PtrToStringAnsi((IntPtr)ds.name);
                Console.WriteLine("source {0} {1}.{2}",name,ds.major,ds.minor);
                if (name == "TW-Brother MFC-J470DW LAN") break;
                msg = 5;
            }
            Check(Entry(&app,null,1,3,0x401,&ds));
            try {
                bool native = false;
                foreach (ProcessModule m in Process.GetCurrentProcess().Modules) {
                    if (m.ModuleName.StartsWith("Br",StringComparison.OrdinalIgnoreCase))
                        Console.WriteLine("module {0}",m.FileName);
                    if (m.FileName.EndsWith(@"\MFJ470DWN\BrTwdFe.ds",StringComparison.OrdinalIgnoreCase))
                        native = true;
                }
                if (!native) throw new Exception("native LAN source not loaded");
                Dump(&app,&ds,3,"default");
                Dump(&app,&ds,1,"supported");
                DumpLayout(&app,&ds,"default");
                if (args.Length == 0) return;
                Set(&app,&ds,"103=0");
                for (int i=1; i<args.Length; ++i)
                    if (args[i].StartsWith("layout=")) Layout(&app,&ds,args[i].Substring(7));
                    else Set(&app,&ds,args[i]);
                Dump(&app,&ds,2,"returned");
                DumpLayout(&app,&ds,"returned");
                Transfer(&app,&ds,parent,args[0]);
            } finally { Entry(&app,null,1,3,0x402,&ds); }
        } finally { Entry(&app,null,1,4,0x302,&parent); }
    }
    [STAThread] static int Main(string[] args) {
        try { using (Form form = new Form()) Run(args,form.Handle); return 0; }
        catch (Exception e) { Console.Error.WriteLine(e); return 1; }
    }
}
