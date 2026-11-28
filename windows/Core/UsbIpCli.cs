using System.Diagnostics;
using System.Text.RegularExpressions;
namespace UsbBridge;
public sealed class UsbIpCli(string executable): IUsbIpDriver {
 public static IReadOnlyList<(int Port,string Bus)> OwnedPorts(string text) {
  var result=new List<(int,string)>();
  foreach(Match block in Regex.Matches(text,@"(?m)^Port (\d+):[^\r\n]*\r?\n(?:(?!Port ).*(?:\r?\n|$))*")) {
   var uri=Regex.Match(block.Value,@"-> usbip://127\.0\.0\.1:3240/([0-9.-]+)(?:\r?\n|$)");
   if(uri.Success && int.TryParse(block.Groups[1].Value,out var port) && port>0) result.Add((port,uri.Groups[1].Value));
  }
  return result;
 }
 public async Task<int> AttachAsync(string bus,CancellationToken ct) {
  var output=await RunAsync(["attach","-r","127.0.0.1","-b",bus,"--once","--terse"],ct);
  if(!int.TryParse(output.Trim(),out var port)||port<=0)throw new IOException("Driver returned an invalid port");return port;
 }
 public async Task CleanupAsync(string bus,CancellationToken ct) {
  await StopAsync(bus,ct);
  foreach(var (port,ownedBus) in OwnedPorts(await RunAsync(["port"],ct))) {
   await StopAsync(ownedBus,ct);
   await RunAsync(["detach","-p",port.ToString(System.Globalization.CultureInfo.InvariantCulture)],ct);
   await StopAsync(ownedBus,ct);
  }
 }
 Task<string> StopAsync(string bus,CancellationToken ct)=>RunAsync(["attach","-r","127.0.0.1","-b",bus,"--stop"],ct);
 public async Task<bool> IsAttachedAsync(int port,CancellationToken ct)=>OwnedPorts(await RunAsync(["port"],ct)).Any(p=>p.Port==port);
 async Task<string> RunAsync(string[] args,CancellationToken ct) {
  if(!File.Exists(executable))throw new FileNotFoundException("Install the pinned signed usbip-win2 driver");
  var info=new ProcessStartInfo(executable){UseShellExecute=false,RedirectStandardOutput=true,RedirectStandardError=true,CreateNoWindow=true};foreach(var a in args)info.ArgumentList.Add(a);
  using var process=Process.Start(info)??throw new IOException("Driver process failed to start");using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(20));
  // Drain both pipes concurrently. Never emit raw driver output into service logs.
  var stdout=process.StandardOutput.ReadToEndAsync(timeout.Token);var stderr=process.StandardError.ReadToEndAsync(timeout.Token);
  try {await process.WaitForExitAsync(timeout.Token);var output=await stdout;await stderr;if(output.Length>1024*1024)throw new IOException("Oversize driver response");if(process.ExitCode!=0)throw new DriverCommandException(args[0],process.ExitCode,"command-failed");return output;}
  catch(OperationCanceledException)when(!ct.IsCancellationRequested){
   if(!process.HasExited)process.Kill(true);
   throw new DriverCommandException(args[0],null,"timeout");
  }
  catch {if(!process.HasExited)process.Kill(true);throw;}
 }
}
