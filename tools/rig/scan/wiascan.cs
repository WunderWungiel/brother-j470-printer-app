// SPDX-License-Identifier: GPL-3.0-or-later
// Framework64 csc /platform:x64 wiascan.cs
// wiascan DEVICE_ID [CATEGORY_GUID OUTPUT_PREFIX [property=value ...]]
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;

[ComImport, Guid("79c07cf1-cbdd-41ee-8ec3-f00080cada7a"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface Manager {
    void EnumDeviceInfo();
    void CreateDevice(int flags, [MarshalAs(UnmanagedType.BStr)] string id, out Item root);
}
[ComImport, Guid("6cba0075-1287-407d-9b77-cf0e030435cc"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface Item {
    void CreateChildItem();
    void DeleteItem();
    void EnumChildItems(IntPtr category, out Items children);
    void FindItemByName();
    void GetItemCategory(out Guid category);
}
[ComImport, Guid("59970af4-cd0d-44d9-ab24-52295630e582"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface Items {
    void Next(int n, out Item item, out int fetched);
}
[StructLayout(LayoutKind.Sequential)]
struct Spec {
    public int kind;
    public IntPtr id;
    public Spec(int number) { kind = 1; id = (IntPtr)number; }
}
[StructLayout(LayoutKind.Explicit, Size=24)]
struct Value {
    [FieldOffset(0)] public ushort type;
    [FieldOffset(8)] public int number;
    [FieldOffset(8)] public IntPtr ptr;
    [FieldOffset(16)] public IntPtr vector;
    public override string ToString() {
        if (type == 72) return Marshal.PtrToStructure(ptr, typeof(Guid)).ToString();
        if (type == 0x1003) {
            int[] values = new int[number];
            Marshal.Copy(vector, values, 0, number);
            return String.Join(",", values);
        }
        return type == 3 ? number.ToString() : "vt=" + type;
    }
}
[ComImport, Guid("98b5e8a0-29cc-491a-aac0-e6db4fdcceb6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface Properties {
    [PreserveSig] int ReadMultiple(int n, ref Spec spec, out Value value);
    void WriteMultiple(int n, ref Spec spec, ref Value value, int first);
    void DeleteMultiple(); void ReadPropertyNames(); void WritePropertyNames();
    void DeletePropertyNames(); void Commit(); void Revert(); void Enum();
    void SetTimes(); void SetClass(); void Stat();
    [PreserveSig] int GetPropertyAttributes(int n, ref Spec spec, out int flags, out Value value);
}
[ComImport, Guid("c39d6942-2f4e-4d04-92fe-4ef4d3a1de5a"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface Transfer {
    [PreserveSig] int Download(int flags, Callback callback);
}
[ComVisible(true), Guid("27d4eaaf-28a6-4ca5-9aab-e678168b9527"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface Callback {
    void TransferCallback(int flags, IntPtr parameters);
    void GetNextStream(int flags, [MarshalAs(UnmanagedType.BStr)] string name,
                       [MarshalAs(UnmanagedType.BStr)] string fullName, out IStream stream);
}

[ComVisible(true), ClassInterface(ClassInterfaceType.None)]
public class WiaScan : Callback {
    [DllImport("ole32.dll")] static extern int PropVariantClear(ref Value value);
    [DllImport("shlwapi.dll", CharSet=CharSet.Unicode, ExactSpelling=true, PreserveSig=false)]
    static extern void SHCreateStreamOnFileEx(string path, int mode, int attributes,
                                             bool create, IntPtr template, out IStream stream);
    string prefix;
    int pages;
    public void TransferCallback(int flags, IntPtr parameters) {}
    public void GetNextStream(int flags, string name, string fullName, out IStream stream) {
        string path = Path.GetFullPath(prefix + "-" + (++pages) + ".bmp");
        Console.WriteLine("stream {0} {1}", fullName, path);
        SHCreateStreamOnFileEx(path, 0x12, 0, true, IntPtr.Zero, out stream);
    }

    static void Dump(Properties p, string stage) {
        foreach (int id in new int[]{4103,4104,4106,4107,4112,4113,4114,3096,6146,6147,
                                    6148,6149,6150,6151,6152,6153,6154,6155,6159}) {
            Spec spec = new Spec(id);
            Value v;
            if (p.ReadMultiple(1, ref spec, out v) == 0)
                Console.WriteLine("{0} {1} {2}", stage, id, v);
            PropVariantClear(ref v);
            int flags;
            if (stage == "default") {
                if (p.GetPropertyAttributes(1, ref spec, out flags, out v) == 0)
                    Console.WriteLine("supported {0} flags={1} {2}", id, flags, v);
                PropVariantClear(ref v);
            }
        }
    }

    static int Run(string[] args) {
        if (IntPtr.Size != 8 || args.Length == 2 || args.Length == 0) return 2;
        Manager manager = (Manager)Activator.CreateInstance(Type.GetTypeFromCLSID(
            new Guid("b6c292bc-7c88-41ee-8b54-8ec92617e599")));
        Item root, item;
        manager.CreateDevice(0, args[0], out root);
        Items items;
        root.EnumChildItems(IntPtr.Zero, out items);
        while (true) {
            int fetched;
            items.Next(1, out item, out fetched);
            if (fetched == 0) break;
            Guid category;
            item.GetItemCategory(out category);
            Console.WriteLine("WIA2 {0} {1}", args[0], category);
            if (args.Length > 1 && category != new Guid(args[1])) continue;
            Properties p = (Properties)item;
            Dump(p, "default");
            if (args.Length == 1) continue;
            for (int i = 3; i < args.Length; i++) {
                string[] pair = args[i].Split('=');
                Console.WriteLine("requested {0}", args[i]);
                Spec spec = new Spec(int.Parse(pair[0]));
                Value v = new Value {type=3, number=int.Parse(pair[1])};
                p.WriteMultiple(1, ref spec, ref v, 2);
            }
            Dump(p, "returned");
            Spec format = new Spec(4106);
            Value fmt;
            if (p.ReadMultiple(1, ref format, out fmt) != 0 ||
                fmt.ToString() != "b96b3cab-0728-11d3-9d7b-0000f81ef32e")
                throw new Exception("Expected BMP");
            PropVariantClear(ref fmt);
            WiaScan sink = new WiaScan {prefix=args[2]};
            int hr = ((Transfer)item).Download(0, sink);
            Console.WriteLine("Download {0:X8} streams={1}", hr, sink.pages);
            return hr == 0 && sink.pages > 0 ? 0 : 1;
        }
        return args.Length == 1 ? 0 : 1;
    }
    static int Main(string[] args) {
        try { return Run(args); }
        catch (Exception e) { Console.Error.WriteLine(e); return 1; }
    }
}
