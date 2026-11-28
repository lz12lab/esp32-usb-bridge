using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text.Json;
using UsbBridgeApp;

// Run on an isolated Windows test machine without the UsbBridge service.
// No settings, driver or pairing credentials are touched. The production client
// must exchange framed messages with an endpoint that forbids creating instances.
if (!OperatingSystem.IsWindows()) { Console.WriteLine("SKIP: Windows pipe ACL test requires Windows."); return; }
using var deadline = new CancellationTokenSource(TimeSpan.FromSeconds(10));
var acl = new PipeSecurity();
acl.SetAccessRuleProtection(true, false);
var sid = WindowsIdentity.GetCurrent().User!;
acl.AddAccessRule(new PipeAccessRule(sid, PipeAccessRights.CreateNewInstance, AccessControlType.Deny));
acl.AddAccessRule(new PipeAccessRule(sid, PipeAccessRights.ReadWrite, AccessControlType.Allow));
using var server = NamedPipeServerStreamAcl.Create("UsbBridge.Control.v1", PipeDirection.InOut, 1,
 PipeTransmissionMode.Byte, PipeOptions.Asynchronous | PipeOptions.FirstPipeInstance, 4096, 4096, acl);
var exchange = Task.Run(async () => {
 await server.WaitForConnectionAsync(deadline.Token);
 var header = new byte[4]; await server.ReadExactlyAsync(header, deadline.Token);
 var n = System.Buffers.Binary.BinaryPrimitives.ReadInt32BigEndian(header);
 if (n is < 1 or > 16384) throw new Exception("Invalid request framing");
 var data = new byte[n]; await server.ReadExactlyAsync(data, deadline.Token);
 var command = JsonSerializer.Deserialize<Command>(data, SettingsStore.Json);
 if (command?.Action != "status") throw new Exception("Wrong command");
 var reply = JsonSerializer.SerializeToUtf8Bytes(new Status("ready"), SettingsStore.Json);
 System.Buffers.Binary.BinaryPrimitives.WriteInt32BigEndian(header, reply.Length);
 await server.WriteAsync(header, deadline.Token); await server.WriteAsync(reply, deadline.Token);
});
var result = await ControlPipe.SendAsync(new("status"));
if (result.State != "ready") throw new Exception("Wrong service response");
await exchange;
Console.WriteLine("PASS: production client exchanges messages without pipe instance creation rights.");

// Storage/runtime are outside this IPC regression's boundary.
namespace UsbBridgeApp {
 record Command(string Action);
 record Status(string State,string? Name=null,bool Paused=false,bool IdentityBlocked=false,string? Error=null);
 static class SettingsStore { public static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web); }
 sealed class BridgeRuntime { public Status Handle(Command _) => throw new NotSupportedException(); }
}
