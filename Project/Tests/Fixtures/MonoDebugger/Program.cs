using System;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Threading;
using Mono.Debugger.Soft;

// VS CodeのMono adapterと同じ公開Soft Debugger APIで、埋込みHostの実停止を検証する。
internal static class Program
{
    private static int Main(string[] args)
    {
        try
        {
            VirtualMachine vm = null;
            for(var attempt = 0; attempt < 100 && vm == null; ++attempt)
            {
                try { vm = VirtualMachineManager.Connect(new IPEndPoint(IPAddress.Loopback, int.Parse(args[0]))); }
                catch(SocketException) { Thread.Sleep(100); }
            }
            if(vm == null) throw new Exception("Mono debugger endpoint did not open.");
            if(vm.GetNextEventSet(10000) == null) throw new Exception("VMStart event was not received.");
            var types = vm.CreateTypeLoadRequest();
            types.TypeNameFilter = new[] { "MonoFixture.Probe" };
            types.Enable();
            var stoppedOnCreate = false;
            StepEventRequest step = null;
            vm.Resume();
            for(var count = 0; count < 100; ++count)
            {
                var events = vm.GetNextEventSet(10000);
                if(events == null) throw new Exception("Debugger event timed out.");
                foreach(var ev in events.Events)
                {
                    if(ev is TypeLoadEvent loaded)
                    {
                        foreach(var callback in new[] { "OnCreate", "OnUpdate" })
                        {
                            var method = loaded.Type.GetMethods().Single(item => item.Name == callback);
                            var location = method.Locations.First(item => item.LineNumber > 0);
                            if(!location.SourceFile.EndsWith("Probe.cs", StringComparison.OrdinalIgnoreCase))
                                throw new Exception("Portable PDB source file did not match the Script.");
                            vm.SetBreakpoint(method, location.ILOffset);
                        }
                    }
                    if(ev is BreakpointEvent stopped)
                    {
                        var frame = stopped.Thread.GetFrames()[0];
                        if(frame.Method.Name == "OnCreate")
                        {
                            stoppedOnCreate = true;
                            Console.WriteLine("PASS: initial OnCreate breakpoint");
                            continue;
                        }
                        if(frame.Method.Name != "OnUpdate" || !stoppedOnCreate)
                            throw new Exception("The expected lifecycle breakpoints did not stop in order.");
                        var deltaTime = frame.Method.GetParameters().Single(parameter => parameter.Name == "deltaTime");
                        if(!(frame.GetValue(deltaTime) is PrimitiveValue value) || !(value.Value is float))
                            throw new Exception("The debugger could not read the deltaTime argument.");
                        Console.WriteLine("PASS: actual Script breakpoint stopped at " + frame.FileName + ":" + frame.LineNumber);
                        step = vm.CreateStepRequest(stopped.Thread);
                        step.Depth = StepDepth.Over;
                        step.Size = StepSize.Line;
                        step.Enable();
                    }
                    if(ev is StepEvent stepped)
                    {
                        var frames = stepped.Thread.GetFrames();
                        if(step == null || frames.Length == 0 || frames[0].Method.Name != "OnUpdate")
                            throw new Exception("Step Over did not return a Script stack frame.");
                        step.Disable();
                        Console.WriteLine("PASS: Step Over, managed stack and argument inspection");
                        vm.Detach();
                        return 0;
                    }
                    if(ev is VMDeathEvent || ev is VMDisconnectEvent) throw new Exception("Host exited without hitting the breakpoint.");
                }
                vm.Resume();
            }
            throw new Exception("Breakpoint was never hit.");
        }
        catch(Exception error)
        {
            Console.Error.WriteLine(error);
            return 1;
        }
    }
}
