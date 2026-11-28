using UsbBridge;
using System.Net;
using System.Net.Sockets;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;

static class PairingTests {
 public static async Task Success(){await using var s=new EnrollmentFixture();var p=await PairingClient.PairAsync("127.0.0.1",null!,default,s.Port);p.Validate();if(p.Token!=EnrollmentFixture.Token||p.CertificateSha256!=s.Pin)throw new Exception("Pairing credentials mismatch");await s.Work;}
 public static Task Timeout()=>Reject("TIME");
 public static Task Busy()=>Reject("BUSY");
 static async Task Reject(string reply){await using var s=new EnrollmentFixture(reply);try{await PairingClient.PairAsync("127.0.0.1",null!,default,s.Port);throw new Exception("Rejection accepted");}catch(IOException){}await s.Work;}
 public static async Task Cancellation(){await using var s=new EnrollmentFixture("HANG");using var stop=new CancellationTokenSource(400);try{await PairingClient.PairAsync("127.0.0.1",null!,stop.Token,s.Port);throw new Exception("Cancellation ignored");}catch(OperationCanceledException){}}
 public static Task EarlyOkay()=>Reject("EARLY");
 public static Task BadToken()=>Reject("BADTOKEN");
 public static Task Failure()=>Reject("FAIL");
 public static async Task WrongNonce(){await using var s=new EnrollmentFixture("NONCE");bool waiting=false;try{await PairingClient.PairAsync("127.0.0.1",()=>waiting=true,default,s.Port);throw new Exception("Wrong nonce accepted");}catch(IOException){}if(waiting)throw new Exception("Prompted before validated WAIT");}
 public static async Task Approval(){await using var s=new EnrollmentFixture("GATE");var waiting=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);var pending=PairingClient.PairAsync("127.0.0.1",()=>waiting.SetResult(),default,s.Port);await waiting.Task.WaitAsync(TimeSpan.FromSeconds(3));await Task.Delay(80);if(pending.IsCompleted)throw new Exception("Credentials returned before approval");s.Approve.SetResult();var p=await pending;if(p.Token!=EnrollmentFixture.Token)throw new Exception("Bad token after approval");}
 public static async Task CancelAfterWait(){await using var s=new EnrollmentFixture("CLOSE");using var stop=new CancellationTokenSource();var waiting=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);var pending=PairingClient.PairAsync("127.0.0.1",()=>waiting.SetResult(),stop.Token,s.Port);await waiting.Task.WaitAsync(TimeSpan.FromSeconds(3));stop.Cancel();try{await pending;throw new Exception("Cancellation ignored");}catch(OperationCanceledException){}await s.Closed.Task.WaitAsync(TimeSpan.FromSeconds(3));}
 public static async Task InvalidInput(){try{await PairingClient.PairAsync("https://device",null!,default);throw new Exception("URL accepted as IP");}catch(ArgumentException){}}
}
sealed class EnrollmentFixture:IAsyncDisposable {
 public const string Token="abcdef0123456789abcdef01234567890123456789abcdef0123456789abcdef";
 readonly TcpListener listener=new(IPAddress.Loopback,0);readonly CancellationTokenSource stop=new();readonly X509Certificate2 cert;
 public int Port{get;}public string Pin{get;}public Task Work{get;}public TaskCompletionSource Approve{get;}=new(TaskCreationOptions.RunContinuationsAsynchronously);public TaskCompletionSource Closed{get;}=new(TaskCreationOptions.RunContinuationsAsynchronously);
 public EnrollmentFixture(string reply="OKAY"){using var key=ECDsa.Create();cert=new CertificateRequest("CN=bridge",key,HashAlgorithmName.SHA256).CreateSelfSigned(DateTimeOffset.UtcNow.AddDays(-1),DateTimeOffset.UtcNow.AddDays(1));Pin=Convert.ToHexStringLower(SHA256.HashData(cert.RawData));listener.Start();Port=((IPEndPoint)listener.LocalEndpoint).Port;Work=Run(reply);}
 async Task Run(string reply){try{using var c=await listener.AcceptTcpClientAsync(stop.Token);using var tls=new SslStream(c.GetStream());await tls.AuthenticateAsServerAsync(new SslServerAuthenticationOptions{ServerCertificate=cert},stop.Token);var hello=new byte[36];await tls.ReadExactlyAsync(hello,stop.Token);if(Encoding.ASCII.GetString(hello,0,4)!="UBP2")throw new Exception("Wrong enrollment version");if(reply=="EARLY"){await tls.WriteAsync(Encoding.ASCII.GetBytes("OKAY"+Token),stop.Token);return;}if(reply=="BUSY"){await tls.WriteAsync("BUSY"u8.ToArray(),stop.Token);return;}await tls.WriteAsync("WAIT"u8.ToArray().Concat(reply=="NONCE"?new byte[32]:hello[4..]).ToArray(),stop.Token);if(reply=="NONCE")return;if(reply=="CLOSE"){try{var n=await tls.ReadAsync(new byte[1],stop.Token);if(n!=0)throw new Exception("Unexpected client payload");}catch(IOException){}Closed.SetResult();return;}if(reply=="GATE"){await Approve.Task.WaitAsync(stop.Token);reply="OKAY";}if(reply=="HANG"){await Task.Delay(Timeout.Infinite,stop.Token);return;}if(reply=="BADTOKEN"){await tls.WriteAsync(Encoding.ASCII.GetBytes("OKAY"+new string('Z',64)),stop.Token);return;}foreach(var b in Encoding.ASCII.GetBytes(reply+(reply=="OKAY"?Token:"")))await tls.WriteAsync(new[]{b},stop.Token);}catch(Exception e)when(e is IOException or OperationCanceledException or System.Security.Authentication.AuthenticationException){} }
 public async ValueTask DisposeAsync(){stop.Cancel();listener.Stop();await Work;cert.Dispose();stop.Dispose();}
}
