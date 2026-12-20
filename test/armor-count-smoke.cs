#:property AllowUnsafeBlocks=true
#:property PublishAot=false
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Terraria.ID;

if (args.Length != 1)
    throw new ArgumentException("请传入构建好的 tefloader.dll 的路径");

var loader = Assembly.LoadFrom(Path.GetFullPath(args[0]));
var fieldApi = loader.GetType("tefloader.Il2CppApi.Field", throwOnError: true)!;
var setter = fieldApi.GetMethod("il2cpp_field_set_value")!
    .CreateDelegate<Func<IntPtr, IntPtr, IntPtr, bool>>();
var getter = fieldApi.GetMethod("il2cpp_field_get_value")!
    .CreateDelegate<Action<IntPtr, IntPtr, IntPtr>>();

unsafe
{
    int next = 53;
    var field = typeof(ArmorIDs.Wing).GetField("Count")!;
    if ((int)field.GetValue(null)! != 52)
        throw new Exception("测试字段未初始化");
    var handle = GCHandle.Alloc(field);
    try
    {
        var ptr = GCHandle.ToIntPtr(handle);
        int actual = 0;
        getter(ptr, IntPtr.Zero, (IntPtr)(&actual));
        if (actual != 52 || !setter(ptr, IntPtr.Zero, (IntPtr)(&next)))
            throw new Exception("装备容量初始读取或写入失败");
        getter(ptr, IntPtr.Zero, (IntPtr)(&actual));
        if (actual != next || (int)field.GetValue(null)! != next || ReadWingCount() != next)
            throw new Exception("装备容量写入或 JIT 读取失败");
    }
    finally
    {
        handle.Free();
    }
}
Console.WriteLine("Armor count smoke test passed");

[MethodImpl(MethodImplOptions.NoInlining)]
static int ReadWingCount() => ArmorIDs.Wing.Count;

namespace Terraria.ID
{
    public class ArmorIDs
    {
        public class Wing
        {
            public static readonly int Count = 52;
        }
    }
}
