using System;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;

namespace tefloader;

/// <summary>给本机调用方单独管理托管 transpiler，不接管普通前后置钩子。</summary>
internal static class ManagedTranspilers
{
    private static readonly object Gate = new();
    private sealed class PatchEntry
    {
        public readonly MethodBase Target;
        public readonly Harmony Owner;
        public PatchEntry(MethodBase target, Harmony owner) { Target = target; Owner = owner; }
    }

    private static readonly Dictionary<int, PatchEntry> Installed = new();
    private static int _nextId;

    public static int Install(IntPtr targetHandle, IntPtr transpilerHandle)
    {
        if (targetHandle == IntPtr.Zero || transpilerHandle == IntPtr.Zero) return 0;
        lock (Gate)
        {
            if (_nextId == int.MaxValue) return 0;
            Harmony? owner = null;
            MethodBase? target = null;
            try
            {
                target = Utils.PtrToObject(targetHandle) as MethodBase;
                var transpiler = Utils.PtrToObject(transpilerHandle) as MethodInfo;
                if (target == null || transpiler == null || !transpiler.IsStatic ||
                    transpiler.ContainsGenericParameters ||
                    !typeof(IEnumerable<CodeInstruction>).IsAssignableFrom(transpiler.ReturnType)) return 0;
                var id = ++_nextId;
                owner = new Harmony($"tefloader.native-transpiler.{id}");
                owner.Patch(target, transpiler: new HarmonyMethod(transpiler));
                Installed.Add(id, new PatchEntry(target, owner));
                return id;
            }
            catch (Exception ex)
            {
                try { if (owner != null && target != null) owner.Unpatch(target, HarmonyPatchType.Transpiler, owner.Id); }
                catch (Exception rollback) { Logger.Error($"Managed transpiler rollback failed: {rollback.GetBaseException().Message}"); }
                Logger.Error($"Managed transpiler install failed: {ex.GetBaseException().Message}");
                return 0;
            }
        }
    }

    public static bool Remove(int id)
    {
        lock (Gate)
        {
            if (!Installed.TryGetValue(id, out var patch)) return false;
            try
            {
                patch.Owner.Unpatch(patch.Target, HarmonyPatchType.Transpiler, patch.Owner.Id);
                return Installed.Remove(id);
            }
            catch (Exception ex)
            {
                Logger.Error($"Managed transpiler removal failed: {ex.GetBaseException().Message}");
                return false;
            }
        }
    }
}
