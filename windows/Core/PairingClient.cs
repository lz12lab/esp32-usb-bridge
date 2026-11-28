using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;

namespace UsbBridge;

public static class PairingClient {
 public static async Task<Pairing> PairAsync(string host,Action? onWaiting,CancellationToken ct,int port=3241) {
  host=host.Trim();
  if(!IPAddress.TryParse(host,out _) || port is <1 or >65535)throw new ArgumentException("请输入 ESP32 的 IP 地址，不要带 http:// 或端口。");
  using var timeout=CancellationTokenSource.CreateLinkedTokenSource(ct);timeout.CancelAfter(TimeSpan.FromSeconds(75));
  using var client=new TcpClient();
  using var closeOnCancel=timeout.Token.Register(client.Dispose);
  byte[]? pin=null;
  try {
   await client.ConnectAsync(host,port,timeout.Token);
   // First enrollment assumes a trusted LAN. Physical approval authorizes the
   // pending request; it does not authenticate this certificate against a MITM.
   using var tls=new SslStream(client.GetStream(),false,(_,cert,_,_)=>{if(cert is null)return false;pin=SHA256.HashData(cert.GetRawCertData());return true;});
   await tls.AuthenticateAsClientAsync(new SslClientAuthenticationOptions{TargetHost=host,EnabledSslProtocols=SslProtocols.Tls12|SslProtocols.Tls13,CertificateRevocationCheckMode=X509RevocationMode.NoCheck},timeout.Token);
   var nonce=RandomNumberGenerator.GetBytes(32);
   await tls.WriteAsync("UBP2"u8.ToArray().Concat(nonce).ToArray(),timeout.Token);
   var status=new byte[4];await tls.ReadExactlyAsync(status,timeout.Token);
   RequireStatus(status,"WAIT");
   var echo=new byte[32];await tls.ReadExactlyAsync(echo,timeout.Token);
   if(!CryptographicOperations.FixedTimeEquals(nonce,echo))throw new IOException("设备配对响应无效，请重试。");
   onWaiting?.Invoke();
   await tls.ReadExactlyAsync(status,timeout.Token);RequireStatus(status,"OKAY");
   var token=new byte[64];await tls.ReadExactlyAsync(token,timeout.Token);
   try {
    if(pin is null || token.Any(b=>!(b>='0'&&b<='9'||b>='a'&&b<='f')))throw new IOException("设备配对凭据无效。");
    var pairing=new Pairing("ESP32 USB Bridge",host,"",port,Convert.ToHexStringLower(pin),Encoding.ASCII.GetString(token));
    pairing.Validate();return pairing;
   }finally{CryptographicOperations.ZeroMemory(token);}
  }catch(Exception e)when(timeout.IsCancellationRequested){
   if(ct.IsCancellationRequested)throw new OperationCanceledException("配对已取消。",e,ct);
   throw new IOException("配对超时，请重新连接并在 60 秒内短按 BOOT。",e);
  }
 }
 static void RequireStatus(byte[] bytes,string expected){
  var status=Encoding.ASCII.GetString(bytes);if(status==expected)return;
  throw status switch {
   "BUSY"=>new DeviceBusyException(),
   "TIME"=>new IOException("确认已超时，请重新连接并在 60 秒内短按 BOOT。"),
   "FAIL"=>new IOException("设备拒绝配对，请重试。"),
   _=>new IOException("设备配对响应无效，请检查固件版本。")
  };
 }
}
