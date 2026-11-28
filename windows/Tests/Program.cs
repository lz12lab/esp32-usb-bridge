using UsbBridge;
using System.Net;
using System.Net.Sockets;
using System.Net.Security;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;

if(args.Contains("--discover-host-test")) {
 foreach(var device in await DiscoveryClient.SearchAsync(default))Console.WriteLine($"{device.Id} {device.Address} {device.Name} {device.State}");
 return;
}
if(args.Contains("--pair-host-test")) {
 var peer=await PairingClient.PairAsync("127.0.0.1",()=>Console.WriteLine("WAIT: awaiting physical approval"),default);
 if(peer.Token!="fedcba9876543210fedcba98765432100123456789abcdef0123456789abcdef")throw new Exception("Firmware interoperability token mismatch");
 Console.WriteLine("C firmware / .NET pairing interoperability passed");return;
}

var tests = new (string, Func<Task>)[] {
 ("USB/IP passive diagnostics time complete responses using original direction", UsbIpLatencyTests.CompleteResponsesAndDirection),
 ("USB/IP passive observer handles 120/240-byte controls and fragmented 64KiB replies", UsbIpLatencyTests.VariableControlAndLargeResponses),
 ("USB/IP passive diagnostics handle unlink races and late responses", UsbIpLatencyTests.UnlinkRaces),
 ("USB/IP passive observer failures leave original traffic intact", UsbIpLatencyTests.ObserverFailuresNeverChangeTraffic),
 ("USB/IP passive windows retain bounded activity and reset on reconnect", UsbIpLatencyTests.BoundedWindowsPendingAndReconnect),
 ("USB/IP session corrects control short-read flag", UsbIpRelayTests.SessionControlShortRead),
 ("USB/IP relay preserves frame boundaries, other flags and 64 KiB payloads", UsbIpRelayTests.FramingAndPayload),
 ("USB/IP relay accepts byte fragments and preserves reverse short/error replies", UsbIpRelayTests.FragmentedReadsAndResponses),
 ("USB/IP relay rejects malformed and truncated frames", UsbIpRelayTests.MalformedAndTruncated),
 ("USB/IP relay cancellation closes both connections", UsbIpRelayTests.CancellationReleasesSockets),
 ("session preserves failing stage despite cleanup failure", ConnectionFailureTests.Stages),
 ("driver exit code retained without raw output", ConnectionFailureTests.DriverExit),
 ("saved devices migrate, persist pause, switch and replace credentials", DeviceSettingsTests.Lifecycle),
 ("discovery unicast fallback finds device without broadcast", DiscoveryTests.UnicastFallback),
 ("discovery validates live UDP replies and deduplicates", DiscoveryTests.Replies),
 ("discovery cancellation stops fallback and receive", DiscoveryTests.CancelFallback),
 ("discovery handles no adapters", DiscoveryTests.Empty),
 ("WAIT notification precedes credentials until physical approval", PairingTests.Approval),
 ("wrong WAIT nonce never prompts", PairingTests.WrongNonce),
 ("cancel after WAIT closes server socket", PairingTests.CancelAfterWait),
 ("OKAY before WAIT is rejected", PairingTests.EarlyOkay),
 ("malformed returned token rejected", PairingTests.BadToken),
 ("pairing FAIL rejected", PairingTests.Failure),
 ("physical enrollment pins certificate", PairingTests.Success),
 ("physical confirmation timeout rejected", PairingTests.Timeout),
 ("busy pairing rejected", PairingTests.Busy),
 ("pairing cancellation closes connection", PairingTests.Cancellation),
 ("malformed address rejected", PairingTests.InvalidInput),
 ("blank-host firmware export opens editor but cannot connect unchanged", ImportBlankHosts),
 ("identity rejection survives failed driver cleanup", SessionTests.IdentitySurvivesCleanupFailure),
 ("session cancellation closes relay and cleans owned driver mount", SessionTests.CancellationCleansMount),
 ("pinned TLS authenticates exact preamble and relays fragmented binary bytes", AuthRelay),
 ("wrong certificate fails closed before token", WrongPin),
 ("FAIL is terminal authentication error", AuthFailure),
 ("BUSY remains retryable", Busy),
 ("cancel interrupts hung TLS response", Cancel),
 ("LAN failure falls back; identity failure never falls back", Fallback),
 ("manual pause and bounded exponential retry policy", Policy),
 ("parse driver ownership without detaching other servers", DriverParsing),
 ("reject malformed pairing secrets and command injection", Validation)
};
foreach (var (name,test) in tests) { await test(); Console.WriteLine("PASS " + name); }
Console.WriteLine($"{tests.Length} tests passed");

static void Check(bool b, string why) { if(!b) throw new Exception(why); }
static async Task Throws<T>(Func<Task> f) where T:Exception { try {await f();} catch(T) {return;} throw new Exception("Expected " + typeof(T).Name); }
static async Task AuthRelay() {
 await using var server = new TlsFixture("OKAY", echo:true);
 using var stream = await Tunnel.ConnectAsync(server.Config, "127.0.0.1", default);
 var bytes = Enumerable.Range(0, 4096).Select(i=>(byte)i).ToArray();
 await stream.WriteAsync(bytes); var received=new byte[bytes.Length]; await stream.ReadExactlyAsync(received);
 Check(received.SequenceEqual(bytes), "binary duplex changed bytes");
 Check(await server.Preamble.Task == "UBR1"+new string('a',64), "preamble mismatch");
}
static async Task WrongPin() {
 await using var server = new TlsFixture("OKAY");
 await Throws<IdentityException>(async()=> {using var s=await Tunnel.ConnectAsync(server.Config with {CertificateSha256=new string('0',64)},"127.0.0.1",default);});
 Check(!server.Preamble.Task.IsCompletedSuccessfully,"token sent to wrong certificate");
}
static async Task AuthFailure() {await using var s=new TlsFixture("FAIL");await Throws<IdentityException>(async()=>{using var c=await Tunnel.ConnectAsync(s.Config,"127.0.0.1",default);});}
static async Task Busy() {await using var s=new TlsFixture("BUSY");await Throws<DeviceBusyException>(async()=>{using var c=await Tunnel.ConnectAsync(s.Config,"127.0.0.1",default);});}
static async Task Cancel() {await using var s=new TlsFixture(null);using var cancel=new CancellationTokenSource(200);await Throws<OperationCanceledException>(async()=>{using var c=await Tunnel.ConnectAsync(s.Config,"127.0.0.1",cancel.Token);});}
static async Task Fallback() {
 var seen=new List<string>(); var config=new Pairing("test","lan","tail",3241,new string('a',64),new string('b',64),"1-1");
 var result=await RouteSelection.TryAsync(config, (host,ct)=> {seen.Add(host);return host=="lan"?Task.FromException<string>(new IOException()):Task.FromResult(host);},default);
 Check(result=="tail" && seen.SequenceEqual(new[]{"lan","tail"}),"route order");
 seen.Clear(); await Throws<IdentityException>(()=>RouteSelection.TryAsync(config,(host,ct)=>{seen.Add(host);return Task.FromException<string>(new IdentityException());},default));
 Check(seen.SequenceEqual(new[]{"lan"}),"identity failure leaked to tailnet");
}
static Task Policy() {var p=new RetryPolicy();p.Pause();Check(!p.CanConnect,"pause ignored");p.Resume();Check(p.CanConnect,"resume ignored");for(int i=0;i<40;i++) Check(p.NextDelay()<=TimeSpan.FromSeconds(60),"unbounded retry");p.BlockIdentity();p.Resume();Check(!p.CanConnect,"resume bypassed identity failure");p.ConfigurationChanged();Check(p.CanConnect,"new config didn't clear identity block");return Task.CompletedTask;}
static Task DriverParsing() {var ports=UsbIpCli.OwnedPorts("Port 01: device in use at full-speed\n -> usbip://127.0.0.1:3240/1-1\nPort 02: device in use at high-speed\n -> usbip://other:3240/1-1\nPort 03: device in use at full-speed\n -> usbip://127.0.0.1:3240/1-2\n");Check(ports.SequenceEqual(new[]{(1,"1-1"),(3,"1-2")}),"ownership parser");return Task.CompletedTask;}
static Task ImportBlankHosts(){var c=new Pairing("test","","",3241,new string('a',64),new string('b',64));c.ValidateForImport();try{c.Validate();throw new Exception("blank routes accepted for connection");}catch(ArgumentException){}return Task.CompletedTask;}
static Task Validation(){var c=new Pairing("test","lan","tail",3241,new string('a',64),new string('b',64),"1-1");c.Validate();foreach(var bad in new[]{c with {Token="secret"},c with {BusId="1-1 --all"},c with {LanHost="https://host"},c with {Port=0},c with {LanHost=null!}}){try{bad.Validate();throw new Exception("invalid pairing accepted");}catch(ArgumentException){}}return Task.CompletedTask;}

sealed class TlsFixture:IAsyncDisposable {
 readonly TcpListener listener=new(IPAddress.Loopback,0); readonly CancellationTokenSource stop=new(); readonly X509Certificate2 cert; readonly Task task;
 public TaskCompletionSource<string> Preamble {get;}=new(TaskCreationOptions.RunContinuationsAsynchronously);
 public Pairing Config {get;}
 public TlsFixture(string? reply,bool echo=false){using var key=RSA.Create(2048);cert=new CertificateRequest("CN=usbbridge",key,HashAlgorithmName.SHA256,RSASignaturePadding.Pkcs1).CreateSelfSigned(DateTimeOffset.UtcNow.AddDays(-1),DateTimeOffset.UtcNow.AddDays(1));listener.Start();Config=new("test","127.0.0.1","",((IPEndPoint)listener.LocalEndpoint).Port,Convert.ToHexStringLower(SHA256.HashData(cert.RawData)),new string('a',64),"1-1");task=Run(reply,echo);}
 async Task Run(string? reply,bool echo){try{using var client=await listener.AcceptTcpClientAsync(stop.Token);using var tls=new SslStream(client.GetStream());await tls.AuthenticateAsServerAsync(new SslServerAuthenticationOptions{ServerCertificate=cert},stop.Token);var preamble=new byte[68];await tls.ReadExactlyAsync(preamble,stop.Token);Preamble.TrySetResult(Encoding.ASCII.GetString(preamble));if(reply==null){await Task.Delay(Timeout.Infinite,stop.Token);return;}foreach(var b in Encoding.ASCII.GetBytes(reply)) await tls.WriteAsync(new[]{b},stop.Token);if(echo){var buffer=new byte[16384];while(true){var n=await tls.ReadAsync(buffer,stop.Token);if(n==0)break;await tls.WriteAsync(buffer.AsMemory(0,n),stop.Token);}}}catch(Exception e) when(e is IOException or OperationCanceledException or System.Security.Authentication.AuthenticationException){} }
 public async ValueTask DisposeAsync(){stop.Cancel();listener.Stop();await task;cert.Dispose();stop.Dispose();}
}
