using System.Net;
using System.Net.Sockets;
namespace UsbBridge;
public interface IUsbIpDriver {Task<int> AttachAsync(string bus,CancellationToken ct);Task CleanupAsync(string bus,CancellationToken ct);Task<bool> IsAttachedAsync(int port,CancellationToken ct);}
public sealed class BridgeSession(IUsbIpDriver driver,int localPort=3240,UsbIpLatencyDiagnostics? diagnostics=null) {
 public async Task RunAsync(Pairing c,Action<string> status,CancellationToken ct) {
  diagnostics?.StartSession();
  using var stop=CancellationTokenSource.CreateLinkedTokenSource(ct);
  var listener=new TcpListener(IPAddress.Loopback,localPort);listener.Server.ExclusiveAddressUse=true;
  Task? relay=null;bool claimed=false;bool primaryFailure=false;string stage="listener";
  try {
   // Claim the listening endpoint before touching mounts. Another listener is a hard error.
   listener.Start(1);claimed=true;
   stage="driver-cleanup";await driver.CleanupAsync(c.BusId,ct);
   stage="network";
   using var remote=await RouteSelection.TryAsync(c,async(host,token)=> {status(host==c.LanHost?"Connecting LAN":"Connecting Tailnet");return await Tunnel.ConnectAsync(c,host,token);},ct);
   relay=AcceptAndRelay(listener,remote,stop.Token,diagnostics);
   stage="driver-attach";var port=await driver.AttachAsync(c.BusId,ct);status("Connected");
   stage="monitor";while(!relay.IsCompleted) {
    await Task.WhenAny(relay,Task.Delay(TimeSpan.FromSeconds(3),ct));ct.ThrowIfCancellationRequested();
    if(!relay.IsCompleted && !await driver.IsAttachedAsync(port,ct))throw new IOException("USB device detached");
   }
   await relay;throw new IOException("USB tunnel disconnected");
  } catch(IdentityException){primaryFailure=true;throw;}
  catch(DeviceBusyException){primaryFailure=true;throw;}
  catch(FileNotFoundException){primaryFailure=true;throw;}
  catch(OperationCanceledException)when(ct.IsCancellationRequested){primaryFailure=true;throw;}
  catch(Exception e)when(e is IOException or SocketException or InvalidOperationException or System.ComponentModel.Win32Exception or OperationCanceledException){primaryFailure=true;throw new ConnectionFailure(stage,e);}
  finally {
   stop.Cancel();listener.Stop();
   if(relay!=null)try{await relay;}catch(Exception e) when(e is IOException or OperationCanceledException or ObjectDisposedException or SocketException){}
   diagnostics?.EndSession();
   using var cleanup=new CancellationTokenSource(TimeSpan.FromSeconds(30));
   if(claimed)try{await driver.CleanupAsync(c.BusId,cleanup.Token);}catch when(primaryFailure){/* Preserve the original failing step; cleanup has already been attempted. */}
   catch(Exception e)when(e is IOException or OperationCanceledException or System.ComponentModel.Win32Exception){throw new ConnectionFailure("cleanup",e);}
  }
 }
 static async Task AcceptAndRelay(TcpListener listener,Stream remote,CancellationToken ct,UsbIpLatencyDiagnostics? diagnostics) {
  using var local=await listener.AcceptTcpClientAsync(ct);
  // One import connection only. There is never a second active authenticated tunnel.
  await UsbIpWindowsRelay.RelayAsync(local.GetStream(),remote,ct,diagnostics);
 }
}
