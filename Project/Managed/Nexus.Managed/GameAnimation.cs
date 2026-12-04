using Nexus.Managed.Interop;

namespace Nexus.Managed;

/// <summary>ネイティブランタイムで評価されるアニメーションの共通再生操作。</summary>
public abstract class GameAnimation
{
    private readonly Entity entity;
    private readonly string typeId;
    private readonly GameComponent component;

    internal GameAnimation(Entity entity, string typeId)
    {
        this.entity = entity;
        this.typeId = typeId;
        component = new(entity, typeId);
    }

    /// <summary>基準の再生速度を取得または設定する。負の値は逆再生。</summary>
    public float PlaybackSpeed
    {
        get => component.Get<float>("playbackSpeed");
        set => component.Set("playbackSpeed", value);
    }

    /// <summary>直接再生するクリップのループ設定を取得または変更する。</summary>
    public bool Loop
    {
        get => component.Get<bool>("loop");
        set => component.Set("loop", value);
    }

    /// <summary>ランタイムに対して再生を要求している場合に true。</summary>
    public bool IsPlaying => component.Get<bool>("playing");

    /// <summary>Pause で一時停止している場合に true。停止や再生完了は IsFinished と合わせて判定する。</summary>
    public bool IsPaused => BitConverter.ToUInt32(Read("IsPaused"), 0) != 0;

    /// <summary>現在の再生位置から再生を開始する。</summary>
    public void Play() => Control("Play");

    /// <summary>時計を進めず、現在の位置を保持する。</summary>
    public void Pause() => Control("Pause");

    /// <summary>一時停止した位置から再開する。</summary>
    public void Resume() => Control("Resume");

    /// <summary>停止して再生位置を先頭へ戻す。</summary>
    public void Stop() => Control("Stop");

    /// <summary>先頭へ戻して再生する。</summary>
    public void Restart() => Control("Restart");

    /// <summary>クリップを先頭から直接再生し、コントローラーの自動遷移を停止する。</summary>
    /// <param name="asset">アセットルートからのクリップ相対パス。</param>
    public void PlayClip(string asset) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, "PlayClip", new ComponentValue { Kind = 4 }, asset);

    /// <summary>割り当て済みコントローラーのステートを先頭から再生し、自動遷移を再開する。</summary>
    /// <param name="name">コントローラーに定義したステート名。</param>
    public void PlayState(string name) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, "PlayState", new ComponentValue { Kind = 4 }, name);

    /// <summary>指定した独立経過秒へ移動する。再生要求は維持する。</summary>
    /// <param name="seconds">再生開始を基準とする、速度適用前の経過秒。</param>
    public void SetTime(float seconds) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, "SetTime", new ComponentValue { Kind = 3, X = seconds });

    /// <summary>等速の直接 Clip 再生を指定した正規化位置へ移す。遷移中や速度カーブ付きの再生ではエラー。</summary>
    /// <param name="position">クリップ先頭を 0、終端を 1 とする位置。ループ時の 1 は次の周回の始点。</param>
    public void SetNormalizedTime(float position) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, "SetNormalizedTime", new ComponentValue { Kind = 3, X = position });

    /// <summary>割り当て済みのコントローラーへ制御を戻し、Entry から再生する。</summary>
    public void UseController() => Control("UseController");

    /// <summary>ループなしの直接再生が終端に達した場合に true。</summary>
    public bool IsFinished => BitConverter.ToUInt32(Read("IsFinished"), 0) != 0;

    /// <summary>直接再生中はクリップ時刻、コントローラー制御中は現在ステートの経過秒。</summary>
    public float CurrentTime => BitConverter.ToSingle(Read("CurrentTime"), 0);

    /// <summary>遷移中は遷移元。直接再生中や未評価の場合は空文字列。</summary>
    public string CurrentState => GameWorld.ComponentEncoding.GetString(Read("CurrentState"));

    /// <summary>遷移中の遷移先。遷移していない場合は空文字列。</summary>
    public string NextState => GameWorld.ComponentEncoding.GetString(Read("NextState"));

    /// <summary>ステート間またはスケルタルクリップ間の遷移を処理している場合に true。</summary>
    public bool IsTransitioning => BitConverter.ToUInt32(Read("IsTransitioning"), 0) != 0;

    /// <summary>直接再生中のクリップ、またはコントローラーの最も重みの大きいクリップのアセット参照。</summary>
    public string CurrentClip => GameWorld.ComponentEncoding.GetString(Read("CurrentClip"));

    /// <summary>現在のクリップの長さを秒で取得する。クリップを解決できない場合は 0。</summary>
    public float Duration => BitConverter.ToSingle(Read("Duration"), 0);

    /// <summary>現在のクリップの評価位置を 0〜1 で取得する。ループ時は周回内の位置。</summary>
    public float NormalizedTime => BitConverter.ToSingle(Read("NormalizedTime"), 0);

    /// <summary>遷移先の重みを 0〜1 で取得する。</summary>
    public float BlendWeight => BitConverter.ToSingle(Read("BlendWeight"), 0);

    /// <summary>現在ステートを名前で判定する。</summary>
    public bool IsInState(string name) => name.Length != 0 && CurrentState == name;

    /// <summary>Bool パラメーターを変更する。存在しないパラメーターや型の不一致はエラー。</summary>
    public void SetBool(string name, bool value) =>
        SetParameter("Bool", name, new ComponentValue { Kind = 1, Integer = value ? 1 : 0 });

    /// <summary>Bool パラメーターの現在値を取得する。</summary>
    public bool GetBool(string name) => GetParameter("Bool", name) != 0;

    /// <summary>Float パラメーターを変更する。有限値を指定する。</summary>
    public void SetFloat(string name, float value) =>
        SetParameter("Float", name, new ComponentValue { Kind = 3, X = value });

    /// <summary>Float パラメーターの現在値を取得する。</summary>
    public float GetFloat(string name) => GetParameter("Float", name);

    /// <summary>Int パラメーターを変更する。評価器の単精度で表せる範囲で使用する。</summary>
    public void SetInt(string name, int value) =>
        SetParameter("Int", name, new ComponentValue { Kind = 2, Integer = value });

    /// <summary>Int パラメーターの現在値を取得する。</summary>
    public int GetInt(string name) => checked((int)GetParameter("Int", name));

    /// <summary>次回以降のコントローラー評価で消費できる Trigger をセットする。</summary>
    public void SetTrigger(string name) =>
        SetParameter("Trigger", name, new ComponentValue { Kind = 1, Integer = 1 });

    /// <summary>まだ消費されていない Trigger を取り消す。</summary>
    public void ResetTrigger(string name) =>
        SetParameter("Trigger", name, new ComponentValue { Kind = 1, Integer = 0 });

    private byte[] Read(string operation) => entity.World.ComponentCall(11, entity.Handle, typeId, operation);

    private float GetParameter(string type, string name) => BitConverter.ToSingle(Read(type + ":" + name), 0);

    private void SetParameter(string type, string name, ComponentValue value) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, type + ":" + name, value);
    private void Control(string operation) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, operation, new ComponentValue { Kind = 1, Integer = 1 });

    internal void CrossFadeSkeletalClip(string asset, float seconds) =>
        entity.World.ComponentCall(10, entity.Handle, typeId, "CrossFadeClip",
            new ComponentValue { Kind = 3, X = seconds }, asset);
}

/// <summary>スケルタルアニメーションの型付きコンポーネントハンドル。</summary>
public sealed class SkeletalAnimation : GameAnimation
{
    internal SkeletalAnimation(Entity entity) : base(entity, "SkeletalAnimation") { }

    /// <summary>現在の姿勢から指定クリップへブレンドし、自動遷移を停止する。</summary>
    /// <param name="asset">骨格クリップのアセット参照。</param>
    /// <param name="seconds">ブレンド時間。0 は即時切り替え。</param>
    public void CrossFadeClip(string asset, float seconds) => CrossFadeSkeletalClip(asset, seconds);
}

/// <summary>プロパティアニメーションの型付きコンポーネントハンドル。</summary>
public sealed class KeyframeAnimation : GameAnimation
{
    internal KeyframeAnimation(Entity entity) : base(entity, "KeyframeAnimation") { }


}

/// <summary>Entity に割り当てられた .nxtimeline の型付き再生ハンドル。</summary>
public sealed class TimelinePlayer
{
    private readonly Entity entity;
    private readonly GameComponent component;
    private const string TypeId = "TimelinePlayer";

    internal TimelinePlayer(Entity entity)
    {
        this.entity = entity;
        component = new(entity, TypeId);
    }

    /// <summary>シーケンスのアセット参照を取得または変更する。</summary>
    public string Asset { get => component.Get<string>("timelineAsset"); set => component.Set("timelineAsset", value); }
    /// <summary>0 以上の再生速度。</summary>
    public float PlaybackSpeed { get => component.Get<float>("speed"); set => component.Set("speed", value); }
    /// <summary>コンポーネントのループ要求。アセット自体のループ設定も適用される。</summary>
    public bool Loop { get => component.Get<bool>("loop"); set => component.Set("loop", value); }
    /// <summary>シーケンスの現在位置を秒で取得する。</summary>
    public float CurrentTime => component.Get<float>("time");
    /// <summary>シーケンスの全長を秒で取得する。</summary>
    public float Duration => BitConverter.ToSingle(Read("Duration"), 0);
    /// <summary>時計の再生要求が有効な場合に true。</summary>
    public bool IsPlaying => component.Get<bool>("playing");
    /// <summary>ループなしのシーケンスが終端に達した場合に true。</summary>
    public bool IsFinished => BitConverter.ToUInt32(Read("IsFinished"), 0) != 0;

    /// <summary>現在位置から再生する。</summary>
    public void Play() => Control("Play");
    /// <summary>現在位置を保持して時計を止める。</summary>
    public void Pause() => Control("Pause");
    /// <summary>現在位置から再開する。</summary>
    public void Resume() => Control("Resume");
    /// <summary>開始位置へ戻し、時計を止める。</summary>
    public void Stop() => Control("Stop");
    /// <summary>開始位置から再生する。</summary>
    public void Restart() => Control("Restart");
    /// <summary>シーケンスの再生位置を指定する。</summary>
    /// <param name="seconds">開始位置からの非負秒。</param>
    public void SetTime(float seconds) =>
        entity.World.ComponentCall(10, entity.Handle, TypeId, "SetTime", new ComponentValue { Kind = 3, X = seconds });

    private byte[] Read(string operation) => entity.World.ComponentCall(11, entity.Handle, TypeId, operation);
    private void Control(string operation) =>
        entity.World.ComponentCall(10, entity.Handle, TypeId, operation, new ComponentValue { Kind = 1, Integer = 1 });
}
