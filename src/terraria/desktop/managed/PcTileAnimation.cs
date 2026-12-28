using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using HarmonyLib;

namespace TefKernel.Desktop;

internal static class PcTileAnimation
{
    // 0 表示沿用原版偏移，自定义偏移加一存储，首帧也能覆盖默认值。
    private static readonly int[] Offsets = new int[ushort.MaxValue + 1];

    public static void SetOffset(int type, int offset) => Offsets[type] = offset + 1;

    // 只在换帧时跨语言更新一次，绘制普通图格无需查字典。
    private static readonly Dictionary<ulong, int> Cells = new();
    private static ulong Key(int type, int x, int y) =>
        ((ulong)(uint)type << 32) | ((ulong)(ushort)x << 16) | (ushort)y;

    public static void SetArea(int type, int x, int y, int width, int height, int offset)
    {
        Offsets[type] = -1;
        for (int i = x; i < x + width; i++)
        for (int j = y; j < y + height; j++)
        {
            ulong key = Key(type, i, j);
            if (offset == 0) Cells.Remove(key);
            else Cells[key] = offset;
        }
    }

    private static int Resolve(int original, ushort type, int x, int y)
    {
        int value = Offsets[type];
        if (value == -1) return Cells.TryGetValue(Key(type, x, y), out int offset) ? offset : 0;
        return value == 0 ? original : value - 1;
    }

    private static readonly (int Width, int Height)[] Sizes = new (int, int)[ushort.MaxValue + 1];

    public static void SetInteractiveSize(int type, int width, int height) =>
        Sizes[type] = (width, height);

    private static bool Include(bool vanilla, ushort type) => vanilla || Sizes[type].Width > 0;

    private static int Dimension(int vanilla, ushort type, bool horizontal)
    {
        var size = Sizes[type];
        return size.Width == 0 ? vanilla : horizontal ? size.Width : size.Height;
    }

    // 仅扩展原版候选入口，保留原版的扫描范围、距离排序和交互优先级。
    public static IEnumerable<CodeInstruction> Collect(IEnumerable<CodeInstruction> instructions)
    {
        var code = new List<CodeInstruction>(instructions);
        int i = CampfireCheck(code);
        code.InsertRange(i + 4, new[] {
            code[i + 1].Clone(), code[i + 2].Clone(),
            CodeInstruction.Call(typeof(PcTileAnimation), nameof(Include))
        });
        return code;
    }

    private static int CampfireCheck(List<CodeInstruction> code)
    {
        int i = code.FindIndex(c => c.opcode == OpCodes.Ldsfld &&
            c.operand is FieldInfo f && f.Name == "Campfires");
        if (i < 0 || i + 4 >= code.Count || !code[i + 1].IsLdloc() ||
            code[i + 2].operand is not FieldInfo field || field.Name != "type" ||
            code[i + 3].opcode != OpCodes.Ldelem_U1)
            throw new InvalidOperationException("Tile candidate check not found");
        return i;
    }

    // 在原版检查宽高之前补上自定义物件尺寸，整件家具共用同一选中状态。
    public static IEnumerable<CodeInstruction> Measure(IEnumerable<CodeInstruction> instructions)
    {
        var code = new List<CodeInstruction>(instructions);
        int i = CampfireCheck(code);
        if (i + 9 >= code.Count || !code[i + 5].LoadsConstant(3) || !code[i + 6].IsStloc() ||
            !code[i + 7].LoadsConstant(2) || !code[i + 8].IsStloc())
            throw new InvalidOperationException("Tile candidate dimensions not found");
        var extra = new List<CodeInstruction>();
        for (int axis = 0; axis < 2; axis++)
        {
            var store = code[i + 6 + axis * 2];
            extra.Add(CodeInstruction.LoadLocal(store.LocalIndex()));
            extra.Add(code[i + 1].Clone());
            extra.Add(code[i + 2].Clone());
            extra.Add(new CodeInstruction(axis == 0 ? OpCodes.Ldc_I4_1 : OpCodes.Ldc_I4_0));
            extra.Add(CodeInstruction.Call(typeof(PcTileAnimation), nameof(Dimension)));
            extra.Add(store.Clone());
        }
        extra[0].MoveLabelsFrom(code[i + 9]);
        code.InsertRange(i + 9, extra);
        return code;
    }

    private static int firstCustom = int.MaxValue;
    public static void SetFirstCustom(int type) => firstCustom = type;
    private static bool IsCustom(int type) => type >= firstCustom;

    // 挖掘和涂漆都会准备渲染目标。自定义贴图已在内存中，不能再按占位资源名请求。
    public static IEnumerable<CodeInstruction> Paint(IEnumerable<CodeInstruction> instructions, ILGenerator generator)
    {
        var code = new List<CodeInstruction>(instructions);
        int array = code.FindIndex(i => i.opcode == OpCodes.Ldsfld &&
            i.operand is FieldInfo f && f.DeclaringType?.FullName == "Terraria.GameContent.TextureAssets" && f.Name == "Tile");
        int request = code.FindIndex(i => i.operand is MethodInfo m && m.Name == "Request");
        if (array < 1 || request <= array + 4 || request + 1 >= code.Count ||
            code[array - 1].opcode != OpCodes.Ldsfld || code[array + 3].operand is not FieldInfo field ||
            field.Name != "TileType" || code[array + 4].opcode != OpCodes.Ldelem_Ref)
            throw new InvalidOperationException("Tile paint request not found");

        var vanilla = generator.DefineLabel();
        var ready = generator.DefineLabel();
        code[array - 1].labels.Add(vanilla);
        code[request + 1].labels.Add(ready);
        for (int i = 0; i < code.Count; i++)
        {
            if (i == array - 1)
            {
                for (int j = array + 1; j <= array + 3; j++)
                    yield return code[j].Clone();
                yield return CodeInstruction.Call(typeof(PcTileAnimation), nameof(IsCustom));
                yield return new CodeInstruction(OpCodes.Brfalse, vanilla);
                for (int j = array; j <= array + 4; j++)
                    yield return code[j].Clone();
                yield return new CodeInstruction(OpCodes.Br, ready);
            }
            yield return code[i];
        }
    }

    // 敲击时原版另画一层放大的图格，源矩形也要跟随当前动画帧。
    public static IEnumerable<CodeInstruction> Hit(IEnumerable<CodeInstruction> instructions)
    {
        var code = new List<CodeInstruction>(instructions);
        int tile = code.FindIndex(i => i.operand is MethodInfo m && m.Name == "GetTileSafely");
        int frame = code.FindLastIndex(i => i.operand is FieldInfo f && f.Name == "frameY");
        int type = code.FindLastIndex(i => i.operand is FieldInfo f && f.Name == "type");
        if (tile < 2 || type <= tile || frame <= type || !code[tile - 2].IsLdloc() ||
            !code[tile - 1].IsLdloc() || !code[type - 1].IsLdloc())
            throw new InvalidOperationException("Hit tile frame not found");
        for (int i = 0; i < code.Count; i++)
        {
            yield return code[i];
            if (i != frame) continue;
            yield return new CodeInstruction(OpCodes.Ldc_I4_0);
            yield return code[type - 1].Clone();
            yield return code[type].Clone();
            yield return code[tile - 2].Clone();
            yield return code[tile - 1].Clone();
            yield return CodeInstruction.Call(typeof(PcTileAnimation), nameof(Resolve));
            yield return new CodeInstruction(OpCodes.Add);
        }
    }

    // 只替换 addFrY 的初始值，避免逐格封送 GetTileDrawData 的 ref/out 参数。
    public static IEnumerable<CodeInstruction> Draw(IEnumerable<CodeInstruction> instructions)
    {
        bool patched = false;
        CodeInstruction? previous = null;
        foreach (var instruction in instructions)
        {
            yield return instruction;
            if (!patched && instruction.opcode == OpCodes.Mul && previous != null && previous.LoadsConstant(38))
            {
                yield return new CodeInstruction(OpCodes.Ldarg_S, (byte)4);
                yield return new CodeInstruction(OpCodes.Ldarg_1);
                yield return new CodeInstruction(OpCodes.Ldarg_2);
                yield return CodeInstruction.Call(typeof(PcTileAnimation), nameof(Resolve));
                patched = true;
            }
            previous = instruction;
        }
        if (!patched) throw new InvalidOperationException("Tile frame offset not found");
    }
}
