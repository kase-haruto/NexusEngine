using System;
using System.Collections.Generic;
using Nexus.Managed;

namespace Fixture;

public enum Phase { Idle = -2, Move = 9 }
[Serializable]
public sealed class Tuning
{
    public double Precision = 1.0000000000000002;
    public List<int> Values = [2, 4];
}

[ScriptType("fixture.fields")]
public sealed class Fields : ScriptBehaviour
{
    [SerializeField] public int Original = 12;
    [Expose] public string Title { get; set; } = "before";
    [SerializeField(Id = "jumpPower", Label = "ジャンプ力", Aliases = new[] { "jump" })]
    private float power = 1;
    [SerializeField(Id = "mode")] public Phase Mode = Phase.Idle;
    [Expose("history")] public List<Phase> History { get; set; } = [Phase.Move, Phase.Idle];
    [SerializeField] public string[] Tags = ["a", "日本語"];
    [Expose] public double Factor { get; set; } = 1.0000000000000002;
    [SerializeField] public Tuning Options = new();
    [SerializeField] public List<bool> Flags = [];
    [Expose] public float[] Weights { get; set; } = [0.25f, 0.75f];

    protected override void OnCreate()
    {
        if (power != 7 || Original != 12 || Title != "before" || Mode != Phase.Move ||
            History[0] != Phase.Idle || Tags[0] != "日本語" || Factor != 1.0000000000000002 ||
            Options.Precision != Factor || Options.Values[1] != 4 || Flags.Count != 0 || Weights[1] != .75f)
            throw new Exception("Invalid restored values.");
        Local.Position += System.Numerics.Vector3.UnitZ * power;
        Local.EulerAngles = new(0, 90, 0);
        Local.Scale = new(2);
        if (Local.Forward.X < .999f || Local.Right.Z > -.999f || Local.Up.Y < .999f ||
            Entity.Transform.Translation.Z != 7 || Local.EulerAngles.Y < 89.99f)
            throw new Exception("Invalid transform proxy.");
        var proxy = Local;
        bool rejected = false;
        var worker = new System.Threading.Thread(() =>
        {
            try { _ = proxy.Position; }
            catch (InvalidOperationException) { rejected = true; }
        });
        worker.Start();
        worker.Join();
        if (!rejected) throw new Exception("Proxy accepted access from another thread.");
        World.Log("Fields.Restored");
    }
}

public sealed class ContactProbe : ScriptBehaviour
{
    private void Check(Collision hit, string phase)
    {
        if (Entity == hit.Other || hit.IsSensor != phase.StartsWith("Trigger") ||
            !GameMath.IsFinite(hit.Point) || hit.Normal.Length() < .9f ||
            (hit.Kind == PhysicsContactKind.Exit) == hit.Other.IsAlive)
            throw new Exception("Invalid contact payload");
        World.Log(phase);
    }
    protected override void OnCollisionEnter(Collision c) => Check(c, "Collision.Enter");
    protected override void OnCollisionStay(Collision c) => Check(c, "Collision.Stay");
    protected override void OnCollisionExit(Collision c) => Check(c, "Collision.Exit");
    protected override void OnTriggerEnter(Collision c) => Check(c, "Trigger.Enter");
    protected override void OnTriggerStay(Collision c) => Check(c, "Trigger.Stay");
    protected override void OnTriggerExit(Collision c) => Check(c, "Trigger.Exit");
}
