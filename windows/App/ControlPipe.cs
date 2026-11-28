using System.IO.Pipes;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text.Json;
using System.Buffers.Binary;
namespace UsbBridgeApp;
static class ControlPipe {
 const string Name="UsbBridge.Control.v1";
 public static async Task ServeAsync(BridgeRuntime runtime,CancellationToken ct){
  var acl=new PipeSecurity();acl.SetAccessRuleProtection(true,false);
  acl.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.NetworkSid,null),PipeAccessRights.FullControl,AccessControlType.Deny));
  foreach(var sid in new[]{WellKnownSidType.LocalSystemSid,WellKnownSidType.BuiltinAdministratorsSid})acl.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(sid,null),PipeAccessRights.FullControl,AccessControlType.Allow));
  acl.AddAccessRule(new PipeAccessRule(new SecurityIdentifier(WellKnownSidType.InteractiveSid,null),PipeAccessRights.ReadWrite,AccessControlType.Allow));
  while(!ct.IsCancellationRequested){
   using var pipe=NamedPipeServerStreamAcl.Create(Name,PipeDirection.InOut,1,PipeTransmissionMode.Byte,PipeOptions.Asynchronous,4096,4096,acl);
   await pipe.WaitForConnectionAsync(ct);using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(5));
   try {var data=await Read(pipe,timeout.Token);var command=JsonSerializer.Deserialize<Command>(data,SettingsStore.Json)??throw new ArgumentException();var result=runtime.Handle(command);await Write(pipe,JsonSerializer.SerializeToUtf8Bytes(result,SettingsStore.Json),timeout.Token);}
   catch(Exception e)when(e is IOException or OperationCanceledException or ArgumentException or JsonException or UnauthorizedAccessException or System.Security.Cryptography.CryptographicException){
    // Never send exception messages: they can contain untrusted input or secrets.
    var code=e is UnauthorizedAccessException?"SAVE_ACCESS_DENIED":e is System.Security.Cryptography.CryptographicException?"SAVE_CRYPTO_FAILED":e is ArgumentException or JsonException?"INVALID_REQUEST":"SERVICE_IO_FAILED";
    try{await Write(pipe,JsonSerializer.SerializeToUtf8Bytes(new Status("操作失败",null,false,false,Error:code),SettingsStore.Json),timeout.Token);}
    catch(Exception io)when(io is IOException or OperationCanceledException){}
   }
  }
 }
 // GenericWrite includes CreateNewInstance on Windows; clients must not request
 // that server-only right. Keep the server ACL restricted to interactive ReadWrite.
 public static async Task<Status> SendAsync(Command command){using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(7));using var pipe=new NamedPipeClientStream(".",Name,PipeAccessRights.ReadWrite,PipeOptions.Asynchronous,TokenImpersonationLevel.Identification,HandleInheritability.None);await pipe.ConnectAsync(timeout.Token);await Write(pipe,JsonSerializer.SerializeToUtf8Bytes(command,SettingsStore.Json),timeout.Token);var result=JsonSerializer.Deserialize<Status>(await Read(pipe,timeout.Token),SettingsStore.Json)??throw new IOException("Invalid service response");if(result.Error is not null)throw new ServiceCommandException(result.Error);return result;}
 static async Task<byte[]> Read(Stream stream,CancellationToken ct){var header=new byte[4];await stream.ReadExactlyAsync(header,ct);var n=BinaryPrimitives.ReadInt32BigEndian(header);if(n is <1 or >65536)throw new IOException("Invalid control message length");var bytes=new byte[n];await stream.ReadExactlyAsync(bytes,ct);return bytes;}
 static async Task Write(Stream stream,byte[] bytes,CancellationToken ct){if(bytes.Length>65536)throw new IOException("Control message too large");var header=new byte[4];BinaryPrimitives.WriteInt32BigEndian(header,bytes.Length);await stream.WriteAsync(header,ct);await stream.WriteAsync(bytes,ct);await stream.FlushAsync(ct);}
}
