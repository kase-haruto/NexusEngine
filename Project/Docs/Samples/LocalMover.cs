using System;
using System.Collections.Generic;
using System.Numerics;
using Nexus.Managed;

namespace Game.Samples;

[Serializable]
public struct MotionSettings
{
    public double DelaySeconds;
    public Vector3 StartAngles;
}

public enum TravelMode { Stopped = 0, Forward = 1, Reverse = -1 }

/// <summary>TransformのあるEntityに追加する。接触を試す場合はColliderを付け、相手をDynamicにする。</summary>
[ScriptType("sample.localMover")]
[ComponentEditor(DisplayName = "Local Mover", Category = "Gameplay", Icon = "component.Script",
    Description = "親空間で移動し、衝突とトリガーを記録します。")]
public sealed class LocalMover : ScriptBehaviour
{
    [SerializeField(Id = "speed", Label = "移動速度", Aliases = new[] { "moveSpeed" })]
    private float speed = 2f;

    [SerializeField(Id = "mode")]
    private TravelMode mode = TravelMode.Forward;

    [SerializeField] public MotionSettings Settings = new() { StartAngles = new Vector3(0, 90, 0) };
    [SerializeField] public string[] Messages = { "接触開始", "接触終了" };
    [Expose("route")] public List<TravelMode> Route { get; set; } = new() { TravelMode.Reverse, TravelMode.Forward };
    [Expose("elapsed", "経過秒数"), ReadOnlyInInspector] public double Elapsed { get; set; }

    private int next;
    private int stays;

    protected override void OnCreate()
    {
        Local.EulerAngles = Settings.StartAngles;
        Local.Scale = Vector3.One;
    }

    protected override void OnUpdate(float deltaTime)
    {
        Elapsed += deltaTime;
        if (Elapsed < Settings.DelaySeconds || mode == TravelMode.Stopped) return;
        Local.Position += Local.Forward * ((int)mode * speed * deltaTime);
    }

    protected override void OnCollisionEnter(Collision hit)
    {
        stays = 0;
        if (Messages.Length > 0) World.Log($"{Messages[0]} {hit.Point} / {hit.Normal}");
    }

    protected override void OnCollisionStay(Collision hit) => ++stays;

    protected override void OnCollisionExit(Collision hit)
    {
        if (Messages.Length > 1) World.Log($"{Messages[1]} Stay={stays}, alive={hit.Other.IsAlive}");
    }

    protected override void OnTriggerEnter(Collision hit)
    {
        if (Route.Count == 0) return;
        next %= Route.Count;
        mode = Route[next++];
    }

    protected override void OnTriggerStay(Collision hit) => Elapsed = 0;
    protected override void OnTriggerExit(Collision hit) => World.Log("トリガーから退出");
}
