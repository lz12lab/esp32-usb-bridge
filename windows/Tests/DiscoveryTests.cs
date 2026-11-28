using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using UsbBridge;
static class DiscoveryTests {
 public static async Task Replies(){
  using var server=new UdpClient(new IPEndPoint(IPAddress.Loopback,0));var endpoint=(IPEndPoint)server.Client.LocalEndPoint!;
  using var stop=new CancellationTokenSource(TimeSpan.FromSeconds(3));
  var response=Task.Run(async()=>{var q=await server.ReceiveAsync(stop.Token);if(q.Buffer.Length!=20||!q.Buffer.AsSpan(0,4).SequenceEqual("UBD1"u8))throw new Exception("Invalid discovery query");
   byte[] Reply(string nonce,string id="AABBCCDDEEFF",int port=3241)=>JsonSerializer.SerializeToUtf8Bytes(new{protocol="LZ12-USB-BRIDGE/1",nonce,id,name="Lz12-USB-BRG-DDEEFF",port,state="ready"});
   var nonce=Convert.ToHexStringLower(q.Buffer[4..]);
   using var rogue=new UdpClient(new IPEndPoint(IPAddress.Loopback,0));await rogue.SendAsync(Reply(nonce,"112233DDEEFF"),q.RemoteEndPoint,stop.Token);
   foreach(var bytes in new[]{"{"u8.ToArray(),new byte[513],Reply(new string('0',32)),Reply(nonce,"bad"),Reply(nonce,port:0),new byte[]{0xff,0xfe},Reply(nonce),Reply(nonce)})await server.SendAsync(bytes,q.RemoteEndPoint,stop.Token);
  });
  var found=await DiscoveryClient.SearchAsync(new[]{new DiscoveryInterface(IPAddress.Loopback,IPAddress.Loopback)},stop.Token,TimeSpan.FromMilliseconds(400),endpoint.Port);
  await response;if(found.Count!=1||found[0].Address!=IPAddress.Loopback.ToString()||found[0].Id!="AABBCCDDEEFF")throw new Exception("Malformed/unrelated replies or duplicates accepted");
 }
 public static async Task UnicastFallback(){
  using var server=new UdpClient(new IPEndPoint(IPAddress.Loopback,0));var endpoint=(IPEndPoint)server.Client.LocalEndPoint!;
  using var stop=new CancellationTokenSource(TimeSpan.FromSeconds(3));
  var response=Task.Run(async()=>{var q=await server.ReceiveAsync(stop.Token);var bytes=JsonSerializer.SerializeToUtf8Bytes(new{protocol="LZ12-USB-BRIDGE/1",nonce=Convert.ToHexStringLower(q.Buffer[4..]),id="AABBCCDDEEFF",name="Lz12-USB-BRG-DDEEFF",port=3241,state="ready"});await server.SendAsync(bytes,q.RemoteEndPoint,stop.Token);});
  var found=await DiscoveryClient.SearchAsync(new[]{new DiscoveryInterface(IPAddress.Loopback,IPAddress.Parse("127.0.0.3"),30)},stop.Token,TimeSpan.FromSeconds(1),endpoint.Port);
  if(found.Count!=1||found[0].Address!="127.0.0.1")throw new Exception("Unicast fallback did not find device when broadcast was unanswered");await response;
 }
 public static async Task CancelFallback(){
  using var server=new UdpClient(new IPEndPoint(IPAddress.Loopback,0));var endpoint=(IPEndPoint)server.Client.LocalEndPoint!;
  using var stop=new CancellationTokenSource();
  var search=DiscoveryClient.SearchAsync(new[]{new DiscoveryInterface(IPAddress.Loopback,IPAddress.Parse("127.0.0.255"),24)},stop.Token,TimeSpan.FromSeconds(3),endpoint.Port);
  await server.ReceiveAsync().WaitAsync(TimeSpan.FromSeconds(2));stop.Cancel();
  try{await search.WaitAsync(TimeSpan.FromSeconds(1));throw new Exception("Discovery cancellation ignored");}catch(OperationCanceledException){}
 }
 public static async Task Empty(){if((await DiscoveryClient.SearchAsync(Array.Empty<DiscoveryInterface>(),default)).Count!=0)throw new Exception("Empty adapters failed");}
}
