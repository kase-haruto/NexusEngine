namespace Nexus.Managed;
/*-----------------------------------------------------------------------------------------
 * ScriptBehaviour
 * - 一つの既存ECS Entityに関連付けるゲームロジックのlifecycle契約
 * - Entityを所有せず、Engine Main threadのcallbackからだけGame APIを使用する
 *---------------------------------------------------------------------------------------*/
/// <summary>エンティティにアタッチされるゲームロジックの基底クラスです。</summary>
public abstract class ScriptBehaviour
{
    private Entity? entity; //< Nativeポインタを持たないwrapper。Destroy後に関連付けを解除する
    private ulong attachment; //< 自身の関連付け。Entityの主Scriptを誤って有効化しない
    private readonly CancellationTokenSource lifetime = new(); //< 世代終了をworkerへ通知する。OnDestroyで完了を待つ
    private readonly List<IDisposable> resources = []; //< event購読・callback登録等の明示的な解除対象
    private readonly List<InputSubscription> inputSubscriptions = [];
    private readonly List<AnimationSubscription> animationSubscriptions = [];
    private ulong animationRevision;
    private bool stopping; //< cleanupから新たな購読を増やして旧世代をrootさせない
    private readonly int thread = Environment.CurrentManagedThreadId; //< resource登録もlifecycleと同じ所有threadへ限定する
    /// <summary>停止・Reload時にcancelされる。Task / Threadの終了はOnDestroyで確認する。</summary>
    protected CancellationToken Lifetime => lifetime.Token;
    /// <summary>外部event等の購読解除を登録する。Disposeでは待機中workerも終了させる。</summary>
    protected T TrackResource<T>(T resource) where T : IDisposable {
        if(thread != Environment.CurrentManagedThreadId) throw new InvalidOperationException("Script resources require the owner thread.");
        if(stopping) { resource.Dispose(); throw new InvalidOperationException("Script cleanup already started."); }
        resources.Add(resource); return resource;
    }
    public Entity Entity => entity ?? throw new InvalidOperationException("ScriptBehaviour is not attached.");
    /// <summary>このエンティティが属するゲーム World です。</summary>
    public GameWorld World => Entity.World;
    public LocalTransformProxy Local => Entity.Local;
    public GameDebug Debug => World.Debug;
    public bool Enabled {
        get => World.TryScript(Entity.Handle, attachment, out var state) ? state.Enabled != 0 : throw new InvalidOperationException("Script attachment is no longer valid.");
        set { if(stopping) throw new InvalidOperationException("Script cleanup already started."); World.EnableScript(Entity.Handle, attachment, value); }
    }
    /// <summary>関連付けごとに一度実行する。無効状態でも初期化は行う。</summary>
    protected virtual void OnCreate() { }
    /// <summary>有効化時に呼ぶ。OnCreate成功より前には呼ばない。</summary>
    protected virtual void OnEnable() { }
    /// <summary>有効なframeだけ更新する。Engine APIはこのthreadから使用する。</summary>
    protected virtual void OnUpdate(float deltaTime) { }
    /// <summary>物理stepの直前に固定秒間隔で呼ぶ。一frameに0回～複数回実行する。</summary>
    protected virtual void OnFixedUpdate(float fixedDeltaTime) { }
    protected virtual void OnCollisionEnter(Collision collision) { }
    protected virtual void OnCollisionStay(Collision collision) { }
    protected virtual void OnCollisionExit(Collision collision) { }
    protected virtual void OnTriggerEnter(Collision collision) { }
    protected virtual void OnTriggerStay(Collision collision) { }
    protected virtual void OnTriggerExit(Collision collision) { }

    internal void DispatchContact(Collision hit)
    {
        switch (hit.IsSensor, hit.Kind)
        {
            case (false, PhysicsContactKind.Enter): OnCollisionEnter(hit); break;
            case (false, PhysicsContactKind.Stay): OnCollisionStay(hit); break;
            case (false, PhysicsContactKind.Exit): OnCollisionExit(hit); break;
            case (true, PhysicsContactKind.Enter): OnTriggerEnter(hit); break;
            case (true, PhysicsContactKind.Stay): OnTriggerStay(hit); break;
            case (true, PhysicsContactKind.Exit): OnTriggerExit(hit); break;
        }
    }
    public GameTime Time => World.Time;
    /// <summary>このScriptの破棄・Reloadで自動取消。無効化中も時計が進めば実行する。</summary>
    protected GameTimer After(double seconds, Action callback, bool unscaled = false) => TrackResource(World.After(seconds, callback, unscaled));
    protected GameTimer Every(double seconds, Action callback, bool unscaled = false) => TrackResource(World.Every(seconds, callback, unscaled));
    /// <summary>無効化・解除・停止時に、有効だったbehaviourだけを停止する。</summary>
    protected virtual void OnDisable() { }
    /// <summary>関連付けを解除する。自前のeventやworkerもここで停止する。破棄済みEntityにはアクセスしない。</summary>
    protected virtual void OnDestroy() { }
    internal void Bind(GameWorld world, Interop.EntityHandle handle, ulong token) { entity = world.Wrap(handle); attachment = token; }
    // 旧Bootstrapの主Script呼出しを維持する。複数Scriptは新Bootstrapのfeature確認が必要。
    internal void Bind(GameWorld world, Interop.EntityHandle handle) => Bind(world, handle, world.Script(handle).Attachment);
    internal void BeginStop() { stopping = true; lifetime.Cancel(); }
    internal void Unbind()
    {
        ClearInputSubscriptions();
        ClearAnimationSubscriptions();
        entity = null; attachment = 0; List<Exception>? failures = null;
        // 一つの解除失敗で残りのdelegate / event参照を残さない。
        for (var index = resources.Count - 1; index >= 0; --index)
            try { resources[index].Dispose(); } catch (Exception exception) { (failures ??= []).Add(exception); }
        resources.Clear(); lifetime.Dispose();
        if (failures != null) throw new AggregateException(failures);
    }
    internal void Create() => OnCreate();
    internal void Enable() => OnEnable();
    /// <summary>OnEnable で登録すると、有効な更新ごとに一致する入力イベントを通知する。</summary>
    protected IDisposable BindInputAction(InputActionReference action, InputTriggerEvent events, Action<InputActions> callback)
    {
        if (stopping || thread != Environment.CurrentManagedThreadId)
            throw new InvalidOperationException("Input subscriptions require an active script owner thread.");
        if (action.Asset.Length == 0 || events == 0 || ((uint)events & ~31u) != 0)
            throw new ArgumentException("An action asset and valid trigger events are required.");
        if (callback == null) throw new ArgumentNullException(nameof(callback));
        var subscription = new InputSubscription(action, events, callback);
        inputSubscriptions.Add(subscription);
        return subscription;
    }
    /// <summary>この Entity のアニメーション通知を購読する。OnEnable で登録する。</summary>
    /// <param name="callback">次回のスクリプト更新時に、マーカーの名前を受け取る。</param>
    /// <returns>購読を個別に解除するハンドル。無効化・破棄・リロード時にも自動解除される。</returns>
    protected IDisposable BindAnimationNotify(Action<string> callback)
    {
        if(stopping || thread != Environment.CurrentManagedThreadId)
            throw new InvalidOperationException("Animation subscriptions require an active script owner thread.");
        if(callback == null) throw new ArgumentNullException(nameof(callback));
        animationSubscriptions.RemoveAll(subscription => subscription.Callback == null);
        if(animationSubscriptions.Count == 0)
            animationRevision = BitConverter.ToUInt64(
                World.ComponentCall(11, Entity.Handle, "SkeletalAnimation", "NotifyRevision"), 0);
        var subscription = new AnimationSubscription(callback);
        animationSubscriptions.Add(subscription);
        return subscription;
    }
    private void DispatchAnimationNotifies()
    {
        animationSubscriptions.RemoveAll(subscription => subscription.Callback == null);
        if(animationSubscriptions.Count == 0) return;

        uint offset = 0;
        ulong revision = 0;
        List<string>? names = null;
        do
        {
            var response = World.ComponentCall(11, Entity.Handle, "SkeletalAnimation", "Notifies", offset: offset);
            if(response.Length < 16) throw new InvalidOperationException("Invalid animation notification response.");
            var pageRevision = BitConverter.ToUInt64(response, 0);
            if(pageRevision == animationRevision) return;
            if(offset != 0 && pageRevision != revision)
                throw new InvalidOperationException("Animation notification snapshot changed during reading.");
            revision = pageRevision;
            var next = BitConverter.ToUInt32(response, 8);
            var count = BitConverter.ToUInt32(response, 12);
            int cursor = 16;
            for(uint index = 0; index < count; ++index)
            {
                if(response.Length - cursor < 4) throw new InvalidOperationException("Invalid animation notification length.");
                var size = checked((int)BitConverter.ToUInt32(response, cursor));
                cursor += 4;
                if(size == 0 || size > response.Length - cursor)
                    throw new InvalidOperationException("Invalid animation notification name.");
                (names ??= []).Add(GameWorld.ComponentEncoding.GetString(response, cursor, size));
                cursor += size;
            }
            if(cursor != response.Length || (next != uint.MaxValue && next <= offset))
                throw new InvalidOperationException("Invalid animation notification pagination.");
            offset = next;
        } while(offset != uint.MaxValue);

        // Callbackによる購読追加・解除で現在の配信が変わらないよう、購読順を固定する。
        animationRevision = revision;
        if(names == null) return;
        var subscriptions = animationSubscriptions.ToArray();
        foreach(var name in names)
        {
            foreach(var subscription in subscriptions)
            {
                if(stopping || !Entity.IsAlive) return;
                subscription.Callback?.Invoke(name);
            }
        }
    }
    internal void Update(float deltaTime)
    {
        inputSubscriptions.RemoveAll(subscription => subscription.Callback == null);
        if (inputSubscriptions.Count != 0)
        {
            // 同じScriptで複数のActionを購読しても一度だけsnapshotを読む。
            var actions = World.ReadActions();
            var count = inputSubscriptions.Count;
            for (var index = 0; index < count && index < inputSubscriptions.Count; ++index)
            {
                var subscription = inputSubscriptions[index];
                if (actions.HasEvent(subscription.Action, subscription.Events))
                    subscription.Callback?.Invoke(actions);
            }
        }
        if(animationSubscriptions.Count != 0)
        {
            DispatchAnimationNotifies();
            if(stopping || !Entity.IsAlive) return;
        }
        OnUpdate(deltaTime);
    }
    internal void FixedUpdate(float deltaTime) => OnFixedUpdate(deltaTime);
    internal void Disable()
    {
        try { OnDisable(); }
        finally { ClearInputSubscriptions(); ClearAnimationSubscriptions(); }
    }
    internal void Destroy() => OnDestroy();

    private void ClearInputSubscriptions()
    {
        foreach (var subscription in inputSubscriptions)
            subscription.Dispose();
        inputSubscriptions.Clear();
    }
    private sealed class InputSubscription(InputActionReference action, InputTriggerEvent events, Action<InputActions> callback) : IDisposable
    {
        public InputActionReference Action { get; } = action;
        public InputTriggerEvent Events { get; } = events;
        public Action<InputActions>? Callback { get; private set; } = callback;
        public void Dispose() => Callback = null;
    }
    private void ClearAnimationSubscriptions()
    {
        foreach(var subscription in animationSubscriptions)
            subscription.Dispose();
        animationSubscriptions.Clear();
    }
    private sealed class AnimationSubscription(Action<string> callback) : IDisposable
    {
        public Action<string>? Callback { get; private set; } = callback;
        public void Dispose() => Callback = null;
    }
}
