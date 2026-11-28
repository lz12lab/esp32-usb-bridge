using UsbBridge;
using System.Net;
using System.Net.Sockets;
static class ConnectionFailureTests {
 public static async Task Stages(){
  await using var server=new TlsFixture("OKAY",true);
  var reserve=new TcpListener(IPAddress.Loopback,0);reserve.Start();var port=((IPEndPoint)reserve.LocalEndpoint).Port;reserve.Stop();
  foreach(var initial in new[]{true,false}){
   try{await new BridgeSession(new FailingDriver(initial),port).RunAsync(server.Config,_=>{},default);throw new Exception("Failure expected");}
   catch(ConnectionFailure e){if(e.Stage!=(initial?"driver-cleanup":"driver-attach"))throw new Exception("Failure stage lost");if(e.Diagnostic.Contains("secret")||e.InnerException?.Message!=(initial?"secret cleanup":"secret attach"))throw new Exception("Raw error leaked");}
  }
 }
 public static async Task DriverExit(){
  if(OperatingSystem.IsWindows())return;
  var file=Path.Combine(Path.GetTempPath(),"usbbridge-test-"+Guid.NewGuid().ToString("N"));
  try{await File.WriteAllTextAsync(file,"#!/bin/sh\nprintf 'private-device-name' >&2\nexit 17\n");File.SetUnixFileMode(file,UnixFileMode.UserRead|UnixFileMode.UserWrite|UnixFileMode.UserExecute);
   try{await new UsbIpCli(file).AttachAsync("1-1",default);throw new Exception("Failure expected");}
   catch(DriverCommandException e){if(e.Operation!="attach"||e.ExitCode!=17||e.Message.Contains("private"))throw new Exception("Driver diagnostic invalid");}
  }finally{File.Delete(file);}
 }
 sealed class FailingDriver(bool initial):IUsbIpDriver {
  int cleanup;
  public Task CleanupAsync(string bus,CancellationToken ct){cleanup++;return initial||cleanup>1?Task.FromException(new IOException("secret cleanup")):Task.CompletedTask;}
  public Task<int> AttachAsync(string bus,CancellationToken ct)=>Task.FromException<int>(new IOException("secret attach"));
  public Task<bool> IsAttachedAsync(int port,CancellationToken ct)=>Task.FromResult(false);
 }
}
