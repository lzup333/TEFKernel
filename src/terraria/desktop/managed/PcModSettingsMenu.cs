using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;
using HarmonyLib;

namespace TefKernel.Desktop;

/// <summary>仅改原版局部列表的行数和点击索引；配置页与存储仍归内核及 Mod。</summary>
internal static class PcModSettingsMenu
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate int OpenMenu(int source);

    private static OpenMenu? _open;
    private static MethodInfo? _text;

    public static bool BindOpenCallback(IntPtr callback)
    {
        if (callback == IntPtr.Zero) return false;
        var language = AccessTools.TypeByName("Terraria.Localization.Language");
        if (language == null) return false;
        _text = AccessTools.Method(language, "GetTextValue", new[] { typeof(string) });
        if (_text == null) return false;
        _open = (OpenMenu)Marshal.GetDelegateForFunctionPointer(callback, typeof(OpenMenu));
        return true;
    }

    private static string Label()
    {
        const string key = "TEFModSettings.Title";
        var text = _text?.Invoke(null, new object[] { key }) as string;
        return string.IsNullOrEmpty(text) || text == key ? "Mod Settings" : text!;
    }

    private static void TitleSelected(int selected, int entry)
    {
        if (selected == entry) _open?.Invoke(1);
    }

    private static void PauseSelected() => _open?.Invoke(2);
    private static bool Field(CodeInstruction i, string name) => i.operand is FieldInfo f && f.Name == name;
    private static bool Call(CodeInstruction i, string name) => i.operand is MethodInfo m && m.Name == name;
    private static bool Loc(CodeInstruction i, bool store) => store ? i.IsStloc() : i.IsLdloc();
    private static CodeInstruction Copy(CodeInstruction i) => new CodeInstruction(i.opcode, i.operand);
    private static CodeInstruction Invoke(string name) => CodeInstruction.Call(typeof(PcModSettingsMenu), name);

    private static void Insert(List<CodeInstruction> codes, int index, List<CodeInstruction> extra)
    {
        extra[0].labels.AddRange(codes[index].labels);
        codes[index].labels.Clear();
        codes.InsertRange(index, extra);
    }

    private static IEnumerable<CodeInstruction> Title(IEnumerable<CodeInstruction> instructions)
    {
        var c = instructions.ToList();
        // 仅匹配 menuMode == 11 且具有原版的 210 / 37 / 8 布局常量。
        int[] mode = Enumerable.Range(0, c.Count - 9).Where(i =>
            Field(c[i], "menuMode") && c[i + 1].LoadsConstant(11) &&
            (c[i + 2].opcode == OpCodes.Bne_Un || c[i + 2].opcode == OpCodes.Bne_Un_S) &&
            c[i + 3].LoadsConstant(210) && Loc(c[i + 4], true) && c[i + 5].LoadsConstant(37) &&
            Loc(c[i + 6], true) && c[i + 7].LoadsConstant(8) && Loc(c[i + 8], true)).ToArray();
        if (mode.Length != 1) throw new InvalidOperationException("title settings branch not found");
        int start = mode[0];
        var end = (System.Reflection.Emit.Label)c[start + 2].operand;
        int stop = c.FindIndex(start + 3, i => i.labels.Contains(end));
        if (stop < 0) throw new InvalidOperationException("title settings branch end not found");
        int[] rows = Enumerable.Range(start + 9, stop - start - 19).Where(i =>
            Loc(c[i], false) && Loc(c[i + 1], false) && Field(c[i + 2], "menu") &&
            c[i + 3].LoadsConstant(5) && c[i + 4].opcode == OpCodes.Ldelem_Ref &&
            Call(c[i + 5], "get_Value") && c[i + 6].opcode == OpCodes.Stelem_Ref &&
            c[i + 7].opcode == OpCodes.Ldarg_0 && Field(c[i + 8], "selectedMenu") &&
            Loc(c[i + 9], false) && Equals(c[i + 1].operand, c[i + 9].operand)).ToArray();
        if (rows.Length != 1) throw new InvalidOperationException("title Back row not found");
        int row = rows[0];
        int index = c[row + 1].LocalIndex();
        var store = new CodeInstruction(OpCodes.Stloc, index);
        c[start + 7].opcode = OpCodes.Ldc_I4;
        c[start + 7].operand = 9;
        Insert(c, row, new List<CodeInstruction>
        {
            Copy(c[row]), Copy(c[row + 1]), Invoke(nameof(Label)), new CodeInstruction(OpCodes.Stelem_Ref),
            Copy(c[row + 7]), Copy(c[row + 8]), Copy(c[row + 1]), Invoke(nameof(TitleSelected)),
            Copy(c[row + 1]), new CodeInstruction(OpCodes.Ldc_I4_1), new CodeInstruction(OpCodes.Add), store,
        });
        return c;
    }

    private static IEnumerable<CodeInstruction> Pause(IEnumerable<CodeInstruction> instructions, ILGenerator generator)
    {
        var c = instructions.ToList();
        int[] anchors = Enumerable.Range(0, c.Count - 21).Where(i =>
            c[i].opcode == OpCodes.Ldarg_1 && Field(c[i + 1], "menu") && c[i + 2].LoadsConstant(118) &&
            c[i + 3].opcode == OpCodes.Ldelem_Ref && Call(c[i + 4], "get_Value") &&
            Loc(c[i + 5], false) && Call(c[i + 12], "DrawLeftSide") &&
            Field(c[i + 15], "leftHover") && Loc(c[i + 16], false) && Call(c[i + 18], "Close")).ToArray();
        int links = c.FindIndex(i => Field(i, "INGAMEOPTIONS_BUTTONS_LEFT") && i.opcode == OpCodes.Stsfld);
        if (anchors.Length != 1 || links < 3 || !Loc(c[links - 3], false) || !c[links - 2].LoadsConstant(1))
            throw new InvalidOperationException("pause left list or Close row not found");
        int count = c[links - 3].LocalIndex();
        int countStore = c.FindLastIndex(links - 4, i => Loc(i, true) && i.LocalIndex() == count);
        int row = anchors[0];
        if (countStore < 0 || countStore >= row || !Loc(c[row + 14], false))
            throw new InvalidOperationException("pause list geometry not found");
        var next = generator.DefineLabel();
        var inc = Copy(c[row + 5]);
        inc.labels.Add(next);
        var extra = new List<CodeInstruction> { Copy(c[row]), Invoke(nameof(Label)) };
        extra.AddRange(c.Skip(row + 5).Take(8).Select(Copy));
        extra.AddRange(new[]
        {
            new CodeInstruction(OpCodes.Brfalse, next), Copy(c[row + 14]), Copy(c[row + 15]),
            Copy(c[row + 16]), new CodeInstruction(OpCodes.Brfalse, next), Invoke(nameof(PauseSelected)),
            inc, new CodeInstruction(OpCodes.Ldc_I4_1), new CodeInstruction(OpCodes.Add),
            new CodeInstruction(OpCodes.Stloc, c[row + 5].LocalIndex()),
        });
        Insert(c, row, extra);
        Insert(c, countStore + 1, new List<CodeInstruction>
        {
            Copy(c[links - 3]), new CodeInstruction(OpCodes.Ldc_I4_1), new CodeInstruction(OpCodes.Add),
            new CodeInstruction(OpCodes.Stloc, count),
        });
        return c;
    }
}
