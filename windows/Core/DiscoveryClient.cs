using System.Collections.Concurrent;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.Json;
namespace UsbBridge;

public sealed record DiscoveredDevice(string Id,string Name,string Address,int Port,string State);
public sealed record DiscoveryInterface(IPAddress Address,IPAddress Broadcast,int PrefixLength=24);
public static class DiscoveryClient {
 public static IReadOnlyList<DiscoveryInterface> GetInterfaces(){
  var result=new List<DiscoveryInterface>();
  foreach(var adapter in NetworkInterface.GetAllNetworkInterfaces()){
   if(adapter.OperationalStatus!=OperationalStatus.Up||adapter.NetworkInterfaceType==NetworkInterfaceType.Loopback)continue;
   foreach(var ip in adapter.GetIPProperties().UnicastAddresses){
    if(ip.Address.AddressFamily!=AddressFamily.InterNetwork||IPAddress.IsLoopback(ip.Address)||ip.PrefixLength is <1 or >30)continue;
    var address=ip.Address.GetAddressBytes();var mask=ip.IPv4Mask.GetAddressBytes();
    var broadcast=new IPAddress(address.Select((b,i)=>(byte)(b|~mask[i])).ToArray());result.Add(new(ip.Address,broadcast,ip.PrefixLength));
   }
  }
  return result.Distinct().ToArray();
 }
 public static Task<IReadOnlyList<DiscoveredDevice>> SearchAsync(CancellationToken ct)=>SearchAsync(GetInterfaces(),ct);
 public static async Task<IReadOnlyList<DiscoveredDevice>> SearchAsync(IEnumerable<DiscoveryInterface> interfaces,CancellationToken ct,TimeSpan? duration=null,int discoveryPort=3242){
  using var deadline=CancellationTokenSource.CreateLinkedTokenSource(ct);deadline.CancelAfter(duration??TimeSpan.FromSeconds(3));
  var found=new ConcurrentDictionary<string,DiscoveredDevice>();
  var nonce=RandomNumberGenerator.GetBytes(16);var query="UBD1"u8.ToArray().Concat(nonce).ToArray();var expected=Convert.ToHexStringLower(nonce);
  await Task.WhenAll(interfaces.Select(async nic=>{
   try {
    using var udp=new UdpClient(new IPEndPoint(nic.Address,0)){EnableBroadcast=true};
    foreach(var destination in new[]{nic.Broadcast,IPAddress.Broadcast}.Distinct()){
     try{await udp.SendAsync(query,new IPEndPoint(destination,discoveryPort),deadline.Token);}catch(SocketException){}
    }
    await Task.WhenAll(Receive(),ProbeUnicast());
    async Task Receive(){
     while(!deadline.IsCancellationRequested){
      try {
       var reply=await udp.ReceiveAsync(deadline.Token);
       if(reply.RemoteEndPoint.Port!=discoveryPort)continue;
       var device=ParseReply(reply.Buffer,reply.RemoteEndPoint.Address,expected);
       if(device!=null)found[device.Id+"|"+device.Address]=device;
      }catch(SocketException e)when(IsUnreachable(e.SocketErrorCode)){
       // UDP probes to ordinary hosts can produce ICMP errors on this shared
       // socket. They do not invalidate replies from other hosts.
      }
     }
    }
    async Task ProbeUnicast(){
     await Task.Delay(TimeSpan.FromMilliseconds(300),deadline.Token);
     // Broadcast can be suppressed by APs. Probe only the local /24, or the
     // actual smaller subnet: at most 254 addresses per interface.
     if(nic.Address.AddressFamily!=AddressFamily.InterNetwork||nic.PrefixLength is <1 or >30)return;
     var bytes=nic.Address.GetAddressBytes();uint address=((uint)bytes[0]<<24)|((uint)bytes[1]<<16)|((uint)bytes[2]<<8)|bytes[3];
     int hostBits=32-Math.Max(24,nic.PrefixLength);uint count=(1u<<hostBits)-1;uint network=address&~count;
     for(uint offset=1;offset<count;offset++){
      deadline.Token.ThrowIfCancellationRequested();uint target=network+offset;
      var destination=new IPAddress(new byte[]{(byte)(target>>24),(byte)(target>>16),(byte)(target>>8),(byte)target});
      try{await udp.SendAsync(query,new IPEndPoint(destination,discoveryPort),deadline.Token);}catch(SocketException){}
      await Task.Delay(2,deadline.Token);
     }
    }
   }catch(Exception e)when(e is SocketException or OperationCanceledException){/* Broadcast may be unavailable; manual IP remains usable. */}
  }));
  ct.ThrowIfCancellationRequested();return found.Values.OrderBy(x=>x.Id).ThenBy(x=>x.Address).ToArray();
 }
 static bool IsUnreachable(SocketError error)=>error is SocketError.ConnectionReset or SocketError.ConnectionRefused or SocketError.HostUnreachable or SocketError.NetworkUnreachable or SocketError.HostDown;
 static DiscoveredDevice? ParseReply(byte[] bytes,IPAddress source,string nonce){
  if(bytes.Length is <1 or >512||source.AddressFamily!=AddressFamily.InterNetwork)return null;
  try {
   using var doc=JsonDocument.Parse(bytes);var root=doc.RootElement;if(root.ValueKind!=JsonValueKind.Object)return null;
   var fields=root.EnumerateObject().ToArray();if(fields.Select(x=>x.Name).Distinct().Count()!=fields.Length)return null;
   string Read(string key)=>root.GetProperty(key).GetString()??"";
   if(Read("protocol")!="LZ12-USB-BRIDGE/1"||Read("nonce")!=nonce)return null;
   var id=Read("id");if(id.Length!=12||id.Any(c=>!(c>='0'&&c<='9'||c>='A'&&c<='F')))return null;
   var name=Read("name");if(name!="Lz12-USB-BRG-"+id[6..])return null;
   var port=root.GetProperty("port").GetInt32();if(port!=3241)return null;
   var state=Read("state");if(state is not ("ready" or "connected" or "pairing"))return null;
   return new(id,name,source.ToString(),port,state);
  }catch(Exception e)when(e is JsonException or KeyNotFoundException or InvalidOperationException or FormatException){return null;}
 }
}
