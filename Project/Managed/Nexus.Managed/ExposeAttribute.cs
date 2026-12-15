namespace Nexus.Managed;
/*-----------------------------------------------------------------------------------------
 * ExposeAttribute
 * - 共通DetailsとLevel保存へ公開するPropertyを明示する
 * - Idを維持すればC#名変更後も値と編集Handleを引き継げる
 *---------------------------------------------------------------------------------------*/
[AttributeUsage(AttributeTargets.Property, Inherited = true)]
public sealed class ExposeAttribute : Attribute
{
    public ExposeAttribute() { }

    /// <summary>保存IDを指定する。表示名を省略すると保存IDを表示する。</summary>
    public ExposeAttribute(string id, string? label = null)
    {
        Id = id;
        Label = label;
    }

    public string? Id { get; set; } //< 未指定時はProperty名。公開後の変更にはAliasesを指定する
    public string? Label { get; set; } //< UI表示。未指定時は有効な保存IDを使う
    public string[] Aliases { get; set; } = []; //< 過去のProperty ID。暗黙の型変換は行わない
}

[AttributeUsage(AttributeTargets.Field)]
public sealed class SerializeField : Attribute
{
    public string? Id { get; set; }
    public string? Label { get; set; }
    public string[] Aliases { get; set; } = [];
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property, AllowMultiple = true)]
public sealed class FormerlySerializedAsAttribute(string oldName) : Attribute
{
    public string OldName { get; } = oldName;
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class InspectorNameAttribute(string displayName) : Attribute
{
    public string DisplayName { get; } = displayName;
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class HideInInspector : Attribute { }

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class TooltipAttribute(string tooltip) : Attribute
{
    public string Tooltip { get; } = tooltip;
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class HeaderAttribute(string header) : Attribute
{
    public string Header { get; } = header;
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class SpaceAttribute(float height = 8) : Attribute
{
    public float Height { get; } = height;
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class RangeAttribute(float min, float max) : Attribute
{
    public float Min { get; } = min;
    public float Max { get; } = max;
}

/// <summary>保存とランタイムでの代入を許可したまま、Detailsでの編集を無効にする。</summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class ReadOnlyInInspectorAttribute : Attribute { }
/*-----------------------------------------------------------------------------------------
 * ScriptTypeAttribute
 * - ソース上のFullNameと独立した永続型ID・Version・旧IDを宣言する
 * - FullNameも互換名として扱い、Phase 4のLevelを作り直さずに使用する
 *---------------------------------------------------------------------------------------*/
[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class ScriptTypeAttribute(string id) : Attribute
{
    public string Id { get; } = id;
    public int Version { get; set; } = 1;
    public string[] Aliases { get; set; } = [];
}

/// <summary>Component Browserの表示ヒント。ゲームの保存IDや実行処理には影響しない。</summary>
[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class ComponentEditorAttribute : Attribute
{
    public string DisplayName { get; set; } = "";
    public string Category { get; set; } = "Gameplay";
    public string Description { get; set; } = "";
    public string Icon { get; set; } = "component.Script";
    public string[] Keywords { get; set; } = [];
}
