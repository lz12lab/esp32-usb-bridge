using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace UsbBridge;

public record Pairing(string Name,string LanHost,string TailnetHost,int Port,string CertificateSha256,string Token,string BusId="1-1",string DeviceId="") {
 public void ValidateForImport()=>ValidateFields(requireHost:false);
 public void Validate()=>ValidateFields(requireHost:true);
 void ValidateFields(bool requireHost) {
  if(string.IsNullOrWhiteSpace(Name) || Name.Length>128 || Port is <1 or >65535 || !Hex(CertificateSha256) || !Hex(Token) || !Regex.IsMatch(BusId??"", @"\A[0-9]{1,5}-[0-9]{1,5}(\.[0-9]{1,3}){0,5}\z")) throw new ArgumentException("Invalid pairing fields");
  if(LanHost is null || TailnetHost is null) throw new ArgumentException("Invalid host");
  if(DeviceId is null || (DeviceId.Length>0&&!Regex.IsMatch(DeviceId,@"\A[0-9a-fA-F]{12}\z")))throw new ArgumentException("Invalid device identifier");
  if(requireHost && string.IsNullOrWhiteSpace(LanHost) && string.IsNullOrWhiteSpace(TailnetHost)) throw new ArgumentException("A host is required");
  foreach(var h in new[]{LanHost,TailnetHost}) if(h.Length>253 || (h.Length>0 && Uri.CheckHostName(h)==UriHostNameType.Unknown)) throw new ArgumentException("Invalid host");
 }
 static bool Hex(string? s)=>s is not null && Regex.IsMatch(s,@"\A[0-9a-f]{64}\z");
 // Never use the generated record formatter: pairing credentials must not reach logs.
 public override string ToString()=>"Paired USB bridge";
}
public sealed class IdentityException:Exception {public IdentityException():base("设备身份或配对凭据验证失败，请重新添加设备"){} }
public sealed class DeviceBusyException:IOException {public DeviceBusyException():base("Device is in use"){} }
public static class Tunnel {
 public static async Task<Stream> ConnectAsync(Pairing c,string host,CancellationToken ct) {
  c.Validate();using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(10));
  var client=new TcpClient();SslStream? tls=null;bool badPin=false;
  try {
   client.Client.SetSocketOption(SocketOptionLevel.Socket,SocketOptionName.KeepAlive,true);
   client.Client.SetSocketOption(SocketOptionLevel.Tcp,SocketOptionName.TcpKeepAliveTime,20);
   client.Client.SetSocketOption(SocketOptionLevel.Tcp,SocketOptionName.TcpKeepAliveInterval,5);
   client.Client.SetSocketOption(SocketOptionLevel.Tcp,SocketOptionName.TcpKeepAliveRetryCount,3);
   await client.ConnectAsync(host,c.Port,timeout.Token);
   // NetworkStream owns the socket so disposing the returned TLS stream closes the connection.
   tls=new SslStream(new NetworkStream(client.Client,ownsSocket:true),false,(_,cert,_,_)=> {
    var valid=cert!=null && CryptographicOperations.FixedTimeEquals(SHA256.HashData(cert.GetRawCertData()),Convert.FromHexString(c.CertificateSha256));
    badPin=!valid;return valid;
   });
   await tls.AuthenticateAsClientAsync(new SslClientAuthenticationOptions {TargetHost=host,EnabledSslProtocols=SslProtocols.Tls12|SslProtocols.Tls13,CertificateRevocationCheckMode=System.Security.Cryptography.X509Certificates.X509RevocationMode.NoCheck},timeout.Token);
   await tls.WriteAsync(Encoding.ASCII.GetBytes("UBR1"+c.Token),timeout.Token);
   var answer=new byte[4];await tls.ReadExactlyAsync(answer,timeout.Token);
   switch(Encoding.ASCII.GetString(answer)) {case "OKAY": return tls;case "FAIL":throw new IdentityException();case "BUSY":throw new DeviceBusyException();default:throw new IOException("Unsupported bridge handshake");}
  } catch(Exception e) {tls?.Dispose();client.Dispose();if(badPin || e is AuthenticationException) throw new IdentityException();if(e is OperationCanceledException && !ct.IsCancellationRequested) throw new IOException("Bridge connection timed out",e);throw;}
 }
 public static async Task RelayAsync(Stream left,Stream right,CancellationToken ct) {
  using var stop=CancellationTokenSource.CreateLinkedTokenSource(ct);
  var a=left.CopyToAsync(right,16384,stop.Token);var b=right.CopyToAsync(left,16384,stop.Token);
  await Task.WhenAny(a,b);stop.Cancel();left.Dispose();right.Dispose();
  try {await Task.WhenAll(a,b);}catch(Exception e) when(e is IOException or OperationCanceledException or ObjectDisposedException){}
 }
}
public static class RouteSelection {
 public static async Task<T> TryAsync<T>(Pairing c,Func<string,CancellationToken,Task<T>> connect,CancellationToken ct) {
  Exception? last=null;
  foreach(var h in new[]{c.LanHost,c.TailnetHost}.Where(h=>!string.IsNullOrWhiteSpace(h)).Distinct()) {
   ct.ThrowIfCancellationRequested();try{return await connect(h,ct);}catch(Exception e) when(e is IOException or SocketException){last=e;}
  }
  throw last??new IOException("No route configured");
 }
}
public sealed class RetryPolicy {
 bool paused,blocked;int failures;
 public bool CanConnect=>!paused&&!blocked;
 public void Pause()=>paused=true;
 public void Resume(){paused=false;failures=0;}
 public void BlockIdentity()=>blocked=true;
 public void ConfigurationChanged(){blocked=false;failures=0;}
 public TimeSpan NextDelay()=>TimeSpan.FromSeconds(Math.Min(60,Math.Pow(2,Math.Min(failures++,6))));
}
