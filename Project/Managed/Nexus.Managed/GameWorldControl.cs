using Nexus.Managed.Interop;

namespace Nexus.Managed;

/// <summary>ProjectのPrefabをAsset UUIDで参照します。</summary>
public readonly struct PrefabReference
{
    public string AssetId { get; }
    public PrefabReference(string assetId) { AssetId = assetId; }
    /// <summary>空文字か、asset:// に続く UUID を読み込みます。</summary>
    public static PrefabReference Parse(string text)
    {
        if(text == null) throw new ArgumentNullException(nameof(text));
        if(text.Length == 0) return default;
        if(text.Length != 44 || !text.StartsWith("asset://", StringComparison.Ordinal) ||
            !Guid.TryParseExact(text.Substring(8), "D", out var id))
            throw new FormatException("PrefabReference requires an asset:// UUID.");
        return new PrefabReference($"asset://{id:D}");
    }
}
public sealed unsafe partial class GameWorld
{
    /// <summary>Project Root内のasset fileの存在を確認する。model/textureの読込は共通Componentの参照から行う。</summary>
    public bool AssetExists(string reference)
    {
        var response=WorldControlCall(2,reference);
        if(response.Length!=4) throw new InvalidOperationException("Invalid asset lookup response.");
        var value=BitConverter.ToUInt32(response,0);
        if(value>1) throw new InvalidOperationException("Invalid asset existence value.");
        return value!=0;
    }
    /// <summary>次frame境界でのLevel遷移を要求する。要求受理後の読込失敗はConsoleへ通知し、現行Worldを維持する。</summary>
    public void RequestLevel(string reference) {
        if(WorldControlCall(1,reference).Length!=0) throw new InvalidOperationException("Unexpected Level request response.");
    }
    /// <summary>Prefabを生成し、配置先のルートEntityを返します。未指定のTransformはアセットの値を使います。</summary>
    public Entity Instantiate(PrefabReference prefab, LocalTransform? transform = null, Entity? parent = null)
    {
        if(string.IsNullOrEmpty(prefab.AssetId)) throw new ArgumentException("A Prefab Asset ID is required.", nameof(prefab));
        var path = ComponentEncoding.GetBytes(prefab.AssetId);
        if(path.Length > 2048) throw new ArgumentOutOfRangeException(nameof(prefab));
        var request = new byte[8 + path.Length + (transform.HasValue ? sizeof(LocalTransform) : 0)];
        Buffer.BlockCopy(path, 0, request, 8, path.Length);
        fixed(byte* data = request)
        {
            *(uint*)data = 3;
            *(uint*)(data + 4) = (uint)path.Length;
            if(transform.HasValue)
            {
                var local = transform.Value;
                Buffer.MemoryCopy(&local, data + 8 + path.Length, sizeof(LocalTransform), sizeof(LocalTransform));
            }
        }
        var response = InvokeWorldCommand("nexus.engine.world", parent?.Handle ?? default, request, true);
        if(response.Length != sizeof(EntityHandle)) throw new InvalidOperationException("Invalid Prefab instance response.");
        fixed(byte* data = response)
        {
            return Wrap(*(EntityHandle*)data);
        }
    }

    private byte[] WorldControlCall(uint operation,string reference)
    {
        if(string.IsNullOrEmpty(reference)) throw new ArgumentException("A Project-relative reference is required.",nameof(reference));
        var path=ComponentEncoding.GetBytes(reference);
        if(path.Length>2048) throw new ArgumentOutOfRangeException(nameof(reference));
        var request=new byte[8+path.Length];
        fixed(byte* data=request) { *(uint*)data=operation; *(uint*)(data+4)=(uint)path.Length; }
        Buffer.BlockCopy(path,0,request,8,path.Length);
        return InvokeWorldCommand("nexus.engine.world",default,request,operation==1);
    }
}
