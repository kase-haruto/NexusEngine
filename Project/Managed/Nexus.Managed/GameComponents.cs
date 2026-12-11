using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;
using Nexus.Managed.Interop;

namespace Nexus.Managed;

/*-----------------------------------------------------------------------------------------
 * ComponentValue / ComponentRequest
 * - GameComponents.hと同じ固定DTO。MonoでもGC参照やpointer fieldを持たせない
 * - 文字列はDTO後続のUTF-8へコピーし、Native ComponentをManaged側に保持しない
 *---------------------------------------------------------------------------------------*/
[StructLayout(LayoutKind.Sequential, Pack = 8)]
internal struct ComponentValue
{
    internal uint Kind, StringLength; //< 境界用kindと後続文字列byte数
    internal int Integer; //< Bool / Int / Enumの値
    internal uint Reserved; //< version 1では0
    internal float X, Y, Z, W; //< Float / Vector値のコピー
}
[StructLayout(LayoutKind.Sequential, Pack = 8)]
internal struct ComponentRequest
{
    internal uint Operation, TypeLength, PropertyLength, Offset, Limit, Reserved; //< GameComponents.hのheader
    internal ComponentValue Value; //< Writeだけが使用する値
}
/*-----------------------------------------------------------------------------------------
 * GameComponent
 * - 共通ECS上の現在のComponentを、Entityと安定Type IDから毎回解決する
 * - instanceやNative pointerを所有しない。削除中は失敗し、再追加後は現在のComponentを参照する
 *---------------------------------------------------------------------------------------*/
public sealed class GameComponent
{
    private readonly Entity entity; //< session寿命のWorld capabilityを借用するwrapper
    public string TypeId { get; } //< class名と独立したReflectionの安定ID
    internal GameComponent(Entity owner, string typeId) { entity = owner; TypeId = typeId; }
    public Entity Entity => entity;
    public ComponentReference Reference => entity.World.Reference(this);
    /// <summary>共通Propertyの値をコピーする。対応型はbool / int / float / string / Vector2～4 / int32 Enum。</summary>
    public unsafe T Get<T>(string propertyId)
    {
        var bytes = entity.World.ComponentCall(4, entity.Handle, TypeId, propertyId);
        if(bytes.Length < sizeof(ComponentValue)) throw new InvalidOperationException("Invalid Component response.");
        ComponentValue value;
        fixed(byte* data = bytes) value = *(ComponentValue*)data;
        if(value.Reserved != 0 || value.StringLength > 3072 || sizeof(ComponentValue) + value.StringLength != bytes.Length)
            throw new InvalidOperationException("Invalid Component value size.");
        object result;
        if(typeof(T) == typeof(bool) && value.Kind == 1 && (value.Integer is 0 or 1)) result = value.Integer != 0;
        else if(typeof(T) == typeof(int) && value.Kind == 2) result = value.Integer;
        else if(typeof(T) == typeof(float) && value.Kind == 3) result = value.X;
        else if(typeof(T) == typeof(EntityReference) && value.Kind == 4) result = EntityReference.Parse(GameWorld.ComponentEncoding.GetString(bytes, sizeof(ComponentValue), checked((int)value.StringLength)));
        else if(typeof(T) == typeof(ComponentReference) && value.Kind == 4) result = ComponentReference.Parse(GameWorld.ComponentEncoding.GetString(bytes, sizeof(ComponentValue), checked((int)value.StringLength)));
        else if(typeof(T) == typeof(string) && value.Kind == 4) result = GameWorld.ComponentEncoding.GetString(bytes, sizeof(ComponentValue), checked((int)value.StringLength));
        else if(typeof(T) == typeof(Vector2) && value.Kind == 5) result = new Vector2(value.X, value.Y);
        else if(typeof(T) == typeof(Vector3) && value.Kind == 6) result = new Vector3(value.X, value.Y, value.Z);
        else if(typeof(T) == typeof(Vector4) && value.Kind == 7) result = new Vector4(value.X, value.Y, value.Z, value.W);
        else if(typeof(T).IsEnum && Enum.GetUnderlyingType(typeof(T)) == typeof(int) && value.Kind == 8) result = Enum.ToObject(typeof(T), value.Integer);
        else throw new InvalidOperationException($"Property {TypeId}.{propertyId} does not match {typeof(T).Name}.");
        return (T)result;
    }
    /// <summary>Detailsと同じsetterで検証して反映する。Play Worldへの変更であり、EditorのUndoは作らない。</summary>
    public void Set<T>(string propertyId, T input)
    {
        ComponentValue value = new() { Reserved = 0 }; string text = "";
        if(input is bool boolean) { value.Kind = 1; value.Integer = boolean ? 1 : 0; }
        else if(input is int integer) { value.Kind = 2; value.Integer = integer; }
        else if(input is float number) { value.Kind = 3; value.X = number; }
        else if(input is EntityReference entityReference) { value.Kind = 4; text = entityReference.ToString(); }
        else if(input is ComponentReference componentReference) { value.Kind = 4; text = componentReference.ToString(); }
        else if(input is string content) { value.Kind = 4; text = content; }
        else if(input is Vector2 vector2) { value.Kind = 5; value.X = vector2.X; value.Y = vector2.Y; }
        else if(input is Vector3 vector3) { value.Kind = 6; value.X = vector3.X; value.Y = vector3.Y; value.Z = vector3.Z; }
        else if(input is Vector4 vector4) { value.Kind = 7; value.X = vector4.X; value.Y = vector4.Y; value.Z = vector4.Z; value.W = vector4.W; }
        else if(input is Enum enumeration && Enum.GetUnderlyingType(enumeration.GetType()) == typeof(int)) { value.Kind = 8; value.Integer = Convert.ToInt32(enumeration); }
        else throw new NotSupportedException("Component values require a supported non-null value type or string.");
        _ = entity.World.ComponentCall(5, entity.Handle, TypeId, propertyId, value, text);
    }
}
/// <summary>共有アセット参照とレンダラー固有の上書きを読み書きする。</summary>
public sealed class GameMaterial
{
    private readonly GameComponent renderer;

    internal GameMaterial(GameComponent component)
    {
        renderer = component;
    }

    public DynamicMaterialInstance CreateDynamicInstance() => CreateDynamicInstance(string.Empty);

    /// <summary>インポート元の材質スロット名に対して独立したインスタンスを作成する。</summary>
    public DynamicMaterialInstance CreateDynamicInstance(string importedSlotName)
    {
        var entity = renderer.Entity;
        if (importedSlotName is null) throw new ArgumentNullException(nameof(importedSlotName));
        var result = entity.World.ComponentCall(12, entity.Handle, renderer.TypeId, importedSlotName);
        if(result.Length != sizeof(ulong)) throw new InvalidOperationException("Invalid dynamic material handle.");
        return new DynamicMaterialInstance(renderer, BitConverter.ToUInt64(result, 0));
    }

    public string Asset
    {
        get => renderer.Get<string>("materialAsset");
        set => renderer.Set("materialAsset", value);
    }

    /// <summary>再インポート後の共有材質の割り当て先。空文字はSlot 0。</summary>
    public string ImportedSlotName
    {
        get => renderer.Get<string>("materialSlotName");
        set => renderer.Set("materialSlotName", value);
    }

    public string BaseColorTexture
    {
        get => renderer.Get<string>("baseColorTexture");
        set => renderer.Set("baseColorTexture", value);
    }

    public bool OverrideEnabled
    {
        get => renderer.Get<bool>("materialEnabled");
        set => renderer.Set("materialEnabled", value);
    }

    public int OverrideSlot
    {
        get => renderer.Get<int>("materialSlot");
        set => renderer.Set("materialSlot", value);
    }

    public Vector4 BaseColor
    {
        get => renderer.Get<Vector4>("materialBaseColor");
        set => renderer.Set("materialBaseColor", value);
    }

    public float Metallic
    {
        get => renderer.Get<float>("materialMetallic");
        set => renderer.Set("materialMetallic", value);
    }

    public float Roughness
    {
        get => renderer.Get<float>("materialRoughness");
        set => renderer.Set("materialRoughness", value);
    }

    public Vector3 Emissive
    {
        get => renderer.Get<Vector3>("materialEmissive");
        set => renderer.Set("materialEmissive", value);
    }

    public float WorldTileSize
    {
        get => renderer.Get<float>("worldTileSize");
        set => renderer.Set("worldTileSize", value);
    }
}

/*-----------------------------------------------------------------------------------------
 * GameWorld (components)
 * - 既存GameServicesの固定protocolを型付きManaged APIへ包む
 * - 呼出側はP/Invoke・function pointer・GCHandleを扱わず、同じsession / Thread検証を使う
 *---------------------------------------------------------------------------------------*/
public enum MaterialParameterHandle
{
    BaseColor = 1, Emissive = 2, Metallic = 3, Roughness = 4, NormalScale = 5, OcclusionStrength = 6
}

public sealed class DynamicMaterialInstance : IDisposable
{
    private readonly GameComponent renderer;
    private ulong token;

    internal DynamicMaterialInstance(GameComponent component, ulong handle)
    {
        renderer = component;
        token = handle;
    }

    /// <summary>組み込みパラメータの安定 ID を取得する。取得した ID は繰り返し利用できる。</summary>
    public static bool TryGetParameterHandle(string name, out MaterialParameterHandle parameter)
    {
        parameter = name switch
        {
            "baseColor" => MaterialParameterHandle.BaseColor,
            "emissive" => MaterialParameterHandle.Emissive,
            "metallic" => MaterialParameterHandle.Metallic,
            "roughness" => MaterialParameterHandle.Roughness,
            "normalScale" => MaterialParameterHandle.NormalScale,
            "occlusionStrength" => MaterialParameterHandle.OcclusionStrength,
            _ => 0
        };
        return parameter != 0;
    }

    public static Type? GetParameterType(MaterialParameterHandle parameter) => parameter switch
    {
        MaterialParameterHandle.BaseColor => typeof(Vector4),
        MaterialParameterHandle.Emissive => typeof(Vector3),
        MaterialParameterHandle.Metallic or MaterialParameterHandle.Roughness or MaterialParameterHandle.NormalScale
            or MaterialParameterHandle.OcclusionStrength => typeof(float),
        _ => null
    };

    public void SetBaseColor(Vector4 value) => SetColor(MaterialParameterHandle.BaseColor, value);
    public void SetEmissive(Vector3 value) => SetVector3(MaterialParameterHandle.Emissive, value);
    public void SetMetallic(float value) => SetFloat(MaterialParameterHandle.Metallic, value);
    public void SetRoughness(float value) => SetFloat(MaterialParameterHandle.Roughness, value);
    public void SetNormalScale(float value) => SetFloat(MaterialParameterHandle.NormalScale, value);
    public void SetOcclusionStrength(float value) => SetFloat(MaterialParameterHandle.OcclusionStrength, value);

    public void SetFloat(MaterialParameterHandle parameter, float value) =>
        Set(parameter, new ComponentValue { Kind = 3, X = value });
    public void SetVector3(MaterialParameterHandle parameter, Vector3 value) =>
        Set(parameter, new ComponentValue { Kind = 6, X = value.X, Y = value.Y, Z = value.Z });
    public void SetColor(MaterialParameterHandle parameter, Vector4 value) =>
        Set(parameter, new ComponentValue { Kind = 7, X = value.X, Y = value.Y, Z = value.Z, W = value.W });

    /// <summary>現在のSlotで指定値だけを継承元へ戻す。</summary>
    public void ResetParameter(MaterialParameterHandle parameter) =>
        _ = Call(16, new ComponentValue { Kind = 2, Integer = (int)parameter });

    /// <summary>このインスタンスが明示的に設定した値を取得する。</summary>
    public unsafe bool TryGetOverride<T>(MaterialParameterHandle parameter, out T output)
    {
        var bytes = Call(15, new ComponentValue { Kind = 2, Integer = (int)parameter });
        if(bytes.Length != sizeof(ComponentValue)) throw new InvalidOperationException("Invalid material parameter response.");
        ComponentValue value;
        fixed(byte* data = bytes) value = *(ComponentValue*)data;
        object? result = value.Kind switch
        {
            3 when typeof(T) == typeof(float) => value.X,
            6 when typeof(T) == typeof(Vector3) => new Vector3(value.X, value.Y, value.Z),
            7 when typeof(T) == typeof(Vector4) => new Vector4(value.X, value.Y, value.Z, value.W),
            _ => null
        };
        if(result is T typed) { output = typed; return true; }
        output = default!;
        return false;
    }

    public void Dispose()
    {
        if(token == 0) return;
        var entity = renderer.Entity;
        try
        {
            _ = entity.World.ComponentCall(14, entity.Handle, renderer.TypeId, offset: (uint)token, limit: (uint)(token >> 32));
        }
        finally
        {
            token = 0;
        }
    }

    private void Set(MaterialParameterHandle parameter, ComponentValue value)
    {
        value.Integer = (int)parameter;
        _ = Call(17, value);
    }

    /// <summary>公開 Graph パラメータの実効値を取得する。</summary>
    public unsafe T GetGraphParameter<T>(string id)
    {
        var bytes = Call(18, default, id);
        if (bytes.Length < sizeof(ComponentValue))
            throw new InvalidOperationException("Invalid graph parameter response.");
        ComponentValue value;
        fixed (byte* source = bytes) value = *(ComponentValue*)source;
        if (value.StringLength != (uint)(bytes.Length - sizeof(ComponentValue)))
            throw new InvalidOperationException("Invalid graph parameter response size.");
        object result = value.Kind switch
        {
            1 => value.Integer != 0,
            3 => value.X,
            4 => GameWorld.ComponentEncoding.GetString(bytes, sizeof(ComponentValue), checked((int)value.StringLength)),
            5 => new Vector2(value.X, value.Y),
            6 => new Vector3(value.X, value.Y, value.Z),
            7 => new Vector4(value.X, value.Y, value.Z, value.W),
            _ => throw new InvalidOperationException("Unknown graph parameter type.")
        };
        return result is T typed ? typed : throw new InvalidOperationException("Graph parameter type mismatch.");
    }

    public void SetGraphParameter(string id, float value) =>
        _ = Call(19, new ComponentValue { Kind = 3, X = value }, id);

    public void SetGraphParameter(string id, bool value) =>
        _ = Call(19, new ComponentValue { Kind = 1, Integer = value ? 1 : 0 }, id);

    public void SetGraphParameter(string id, Vector2 value) =>
        _ = Call(19, new ComponentValue { Kind = 5, X = value.X, Y = value.Y }, id);

    public void SetGraphParameter(string id, Vector3 value) =>
        _ = Call(19, new ComponentValue { Kind = 6, X = value.X, Y = value.Y, Z = value.Z }, id);

    public void SetGraphParameter(string id, Vector4 value) =>
        _ = Call(19, new ComponentValue { Kind = 7, X = value.X, Y = value.Y, Z = value.Z, W = value.W }, id);

    public void ResetGraphParameter(string id) => _ = Call(20, default, id);

    /// <summary>Texture2D の Content 参照または Sampler のプリセット名を設定する。</summary>
    public void SetGraphParameter(string id, string value) =>
        _ = Call(19, new ComponentValue { Kind = 4 }, id, value);

    private byte[] Call(uint operation, ComponentValue value, string propertyId = "", string text = "")
    {
        if(token == 0) throw new ObjectDisposedException(nameof(DynamicMaterialInstance));
        var entity = renderer.Entity;
        return entity.World.ComponentCall(operation, entity.Handle, renderer.TypeId, propertyId, value: value, text: text,
            offset: (uint)token, limit: (uint)(token >> 32));
    }
}

public sealed unsafe partial class GameWorld
{
    internal static readonly UTF8Encoding ComponentEncoding = new(false, true); //< 不正なUTF-16を暗黙置換しない
    internal byte[] ComponentCall(uint operation, EntityHandle target, string typeId, string propertyId = "",
        ComponentValue value = default, string text = "", uint offset = 0, uint limit = 0)
    {
        var mutates = operation is 2 or 3 or 5 or 10 or 12 or 13 or 14 or 16 or 17 or 19 or 20;
        if(mutates) WriteAccess(); else Access();
        if(target.World != 0) Access(target);
        if(servicesClient == 0) throw new InvalidOperationException("Component API requires Game services.");
        if(string.IsNullOrEmpty(typeId)) throw new ArgumentException("A stable Component Type ID is required.", nameof(typeId));
        if(propertyId == null) throw new ArgumentNullException(nameof(propertyId));
        if(sizeof(ComponentRequest) != 56 || sizeof(ComponentValue) != 32) throw new InvalidOperationException("Component ABI layout mismatch.");
        var type = ComponentEncoding.GetBytes(typeId); var property = ComponentEncoding.GetBytes(propertyId); var content = ComponentEncoding.GetBytes(text);
        if(type.Length > 512 || property.Length > 512 || content.Length > 3072) throw new ArgumentOutOfRangeException(nameof(typeId), "Component protocol size limit exceeded.");
        value.StringLength = checked((uint)content.Length);
        var header = new ComponentRequest { Operation = operation, TypeLength = (uint)type.Length, PropertyLength = (uint)property.Length,
            Offset = offset, Limit = limit, Reserved = 0, Value = value };
        var request = new byte[checked(sizeof(ComponentRequest) + type.Length + property.Length + content.Length)];
        if(request.Length > 4096) throw new ArgumentOutOfRangeException(nameof(text));
        Buffer.BlockCopy(type, 0, request, sizeof(ComponentRequest), type.Length);
        Buffer.BlockCopy(property, 0, request, sizeof(ComponentRequest) + type.Length, property.Length);
        Buffer.BlockCopy(content, 0, request, sizeof(ComponentRequest) + type.Length + property.Length, content.Length);
        fixed(byte* input = request) *(ComponentRequest*)input = header;
        var result = InvokeWorldCommand("nexus.engine.components", target, request, mutates);
        if(mutates && operation != 12 && result.Length != 0) throw new InvalidOperationException("Unexpected Component mutation response.");
        return result;
    }
    /// <summary>共通のsession / Thread / Reload検査後に固定Engine protocolを呼び出す。</summary>
    private byte[] InvokeWorldCommand(string id, EntityHandle target, byte[] request, bool write)
    {
        if(write) WriteAccess(); else Access();
        if(target.World != 0) Access(target);
        if(servicesClient == 0) throw new InvalidOperationException("World API requires Game services.");
        if(request.Length > 4096) throw new ArgumentOutOfRangeException(nameof(request));
        var key = ComponentEncoding.GetBytes(id); var output = new byte[4096]; uint length = 0;
        fixed(byte* input = request) fixed(byte* name = key) fixed(byte* response = output) {
            Check(services.Invoke(servicesClient, new NativeString { Data = name, Length = (uint)key.Length }, 1, target,
                new NativeBytes { Data = input, Length = (uint)request.Length }, response, 4096, &length));
        }
        if(length > 4096) throw new InvalidOperationException("Invalid Component response length.");
        return output.AsSpan(0, (int)length).ToArray();
    }
    /// <summary>最大64 EntityのLocal Transformを一回のInteropでコピーする。</summary>
    public LocalTransform[] GetTransforms(params Entity[] entities)
    {
        if(entities == null) throw new ArgumentNullException(nameof(entities));
        if(entities.Length > 64) throw new ArgumentOutOfRangeException(nameof(entities));
        if(sizeof(EntityHandle) != 16 || sizeof(LocalTransform) != 40) throw new InvalidOperationException("Transform ABI layout mismatch.");
        var request = new byte[8 + entities.Length * 16];
        fixed(byte* data = request) {
            *(uint*)data = 1; *(uint*)(data + 4) = (uint)entities.Length;
            for(var index = 0; index < entities.Length; ++index) {
                var entity = entities[index] ?? throw new ArgumentNullException(nameof(entities)); Access(entity.Handle);
                *(EntityHandle*)(data + 8 + index * 16) = entity.Handle;
            }
        }
        var output = InvokeWorldCommand("nexus.engine.transforms", default, request, false);
        if(output.Length != entities.Length * 40) throw new InvalidOperationException("Invalid Transform batch response.");
        var values = new LocalTransform[entities.Length];
        fixed(byte* data = output)
            for(var index = 0; index < values.Length; ++index) values[index] = *(LocalTransform*)(data + index * 40);
        return values;
    }
    /// <summary>最大64件を全件検証後に更新する。不正Handle / 値を含む場合は一件も反映しない。</summary>
    public void SetTransforms(Entity[] entities, LocalTransform[] values)
    {
        if(entities == null) throw new ArgumentNullException(nameof(entities));
        if(values == null) throw new ArgumentNullException(nameof(values));
        if(entities.Length != values.Length || entities.Length > 64) throw new ArgumentException("Transform batch requires matching arrays of at most 64 items.");
        if(sizeof(EntityHandle) != 16 || sizeof(LocalTransform) != 40) throw new InvalidOperationException("Transform ABI layout mismatch.");
        var request = new byte[8 + entities.Length * 56];
        fixed(byte* data = request) {
            *(uint*)data = 2; *(uint*)(data + 4) = (uint)entities.Length;
            for(var index = 0; index < entities.Length; ++index) {
                var entity = entities[index] ?? throw new ArgumentNullException(nameof(entities)); Access(entity.Handle);
                *(EntityHandle*)(data + 8 + index * 56) = entity.Handle;
                *(LocalTransform*)(data + 24 + index * 56) = values[index];
            }
        }
        if(InvokeWorldCommand("nexus.engine.transforms", default, request, true).Length != 0)
            throw new InvalidOperationException("Unexpected Transform mutation response.");
    }
    /// <summary>既存ECSで指定Componentを持つEntityを列挙する。列挙中に構造変更を挟まない。</summary>
    public IReadOnlyList<Entity> Query(string componentTypeId)
    {
        var result = new List<Entity>(); uint offset = 0;
        for(;;) {
            var page = ComponentCall(6, default, componentTypeId, offset: offset, limit: 255);
            if(page.Length < 8) throw new InvalidOperationException("Invalid Component query header.");
            var count = BitConverter.ToUInt32(page, 0); var next = BitConverter.ToUInt32(page, 4);
            if(count > 255 || page.Length != 8 + count * 16) throw new InvalidOperationException("Invalid Component query size.");
            fixed(byte* data = page)
                for(uint index = 0; index < count; ++index) result.Add(Wrap(*(EntityHandle*)(data + 8 + index * 16)));
            if(next == uint.MaxValue) return result;
            if(count == 0 || next <= offset) throw new InvalidOperationException("Invalid Component query cursor.");
            offset = next;
        }
    }
}
