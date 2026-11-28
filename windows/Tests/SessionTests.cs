using UsbBridge;
using System.Net.Sockets;
static class SessionTests {
 public static async Task CancellationCleansMount() {
  await using var server=new TlsFixture("OKAY",true);var listener=new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback,0);listener.Start();var port=((System.Net.IPEndPoint)listener.LocalEndpoint).Port;listener.Stop();var driver=new LocalDriver(port);using var cancel=new CancellationTokenSource();
  var diagnostics=new UsbIpLatencyDiagnostics();var session=new BridgeSession(driver,port,diagnostics);var task=session.RunAsync(server.Config,_=>{},cancel.Token);
  await driver.Attached.Task.WaitAsync(TimeSpan.FromSeconds(5));cancel.Cancel();
  try{await task.WaitAsync(TimeSpan.FromSeconds(5));}catch(OperationCanceledException){}
  if(driver.Cleanups!=2||driver.Client?.Connected==true)throw new Exception("Cancellation leaked driver mount");
  if(diagnostics.Snapshot().SessionId!=1||diagnostics.Snapshot().DisabledReason!="session-ended")throw new Exception("Session diagnostics lifecycle was not completed");
 }
 public static async Task IdentitySurvivesCleanupFailure() {
  await using var server=new TlsFixture("FAIL");var listener=new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback,0);listener.Start();var port=((System.Net.IPEndPoint)listener.LocalEndpoint).Port;listener.Stop();
  try {await new BridgeSession(new BrokenCleanupDriver(),port).RunAsync(server.Config,_=>{},default);}catch(IdentityException){return;}
  throw new Exception("Identity failure masked by cleanup");
 }
 sealed class BrokenCleanupDriver:IUsbIpDriver {
  int count;public Task CleanupAsync(string b,CancellationToken ct)=>++count==1?Task.CompletedTask:Task.FromException(new IOException("cleanup error"));
  public Task<int> AttachAsync(string b,CancellationToken ct)=>Task.FromResult(1);
  public Task<bool> IsAttachedAsync(int p,CancellationToken ct)=>Task.FromResult(false);
 }
 sealed class LocalDriver(int localPort): IUsbIpDriver {
  public int Cleanups;public TcpClient? Client;public TaskCompletionSource Attached=new(TaskCreationOptions.RunContinuationsAsynchronously);
  public Task CleanupAsync(string b,CancellationToken ct){Cleanups++;Client?.Dispose();Client=null;return Task.CompletedTask;}
  public async Task<int> AttachAsync(string bus,CancellationToken ct){Client=new TcpClient();await Client.ConnectAsync("127.0.0.1",localPort,ct);Attached.TrySetResult();return 1;}
  public Task<bool> IsAttachedAsync(int port,CancellationToken ct)=>Task.FromResult(Client!=null);
 }
}
