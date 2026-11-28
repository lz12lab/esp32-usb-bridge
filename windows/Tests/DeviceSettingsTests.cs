using System.Text.Json;
using UsbBridge;
static class DeviceSettingsTests {
 static Pairing Device(string name,char pin)=>new(name,"192.168.1.2","",3241,new string(pin,64),new string('a',64));
 public static Task Lifecycle(){
  var a=Device("A",'a');var b=Device("B",'b');
  var old=JsonSerializer.Deserialize<DeviceSettings>(JsonSerializer.Serialize(new {Pairing=a,Paused=true,IdentityBlocked=false}))!.Normalize();
  Check(old.Devices().Count==1&&old.Paused,"old settings migrated without unpausing");
  var two=old.Import(b);Check(two.Devices().Count==2&&two.Pairing==b&&!two.Paused,"import preserves existing device and selects new one");
  var paused=two with{Paused=true};var restored=JsonSerializer.Deserialize<DeviceSettings>(JsonSerializer.Serialize(paused))!.Normalize();
  Check(restored.Paused&&restored.Devices().Count==2,"pause and list survive restart");
  var selected=restored.Select(a.CertificateSha256);Check(selected.Pairing==a&&!selected.Paused,"switch saved device resumes without pairing");
  var renewed=a with{Token=new string('c',64),LanHost="192.168.1.9"};
  var updated=selected.Import(renewed);Check(updated.Devices().Count==2&&updated.Pairing==renewed,"re-pair replaces credentials without duplicate");
  try{updated.Select(new string('d',64));throw new Exception("unknown selection accepted");}catch(ArgumentException){}
  Check(updated.Pairing==renewed,"failed selection leaves original immutable state");
  var blocked=updated with{IdentityBlocked=true};
  var back=blocked.Select(b.CertificateSha256).Select(a.CertificateSha256);
  Check(back.IdentityBlocked,"switching away and back cannot clear identity rejection");
  Check(!back.Import(renewed).IdentityBlocked,"physical re-pair clears identity rejection");
  return Task.CompletedTask;
 }
 static void Check(bool ok,string reason){if(!ok)throw new Exception(reason);}
}
