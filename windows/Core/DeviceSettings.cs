namespace UsbBridge;

// Keep the original single-device fields readable when upgrading settings.bin.
public sealed record DeviceSettings(Pairing? Pairing=null,bool Paused=false,bool IdentityBlocked=false,Pairing[]? SavedDevices=null,string[]? BlockedDevices=null) {
 string[] Blocked()=> (BlockedDevices??[]).Concat(IdentityBlocked&&Pairing is not null?[Pairing.CertificateSha256]:Array.Empty<string>()).Distinct().ToArray();
 public IReadOnlyList<Pairing> Devices() {
  var devices=(SavedDevices??[]).ToList();
  if(Pairing is not null){devices.RemoveAll(p=>p.CertificateSha256==Pairing.CertificateSha256);devices.Add(Pairing);}
  return devices.DistinctBy(p=>p.CertificateSha256).ToArray();
 }
 public DeviceSettings Normalize(){
  var devices=Devices().ToArray();if(devices.Length>32)throw new ArgumentException("Too many saved devices");
  foreach(var p in devices)p.Validate();
  return this with{SavedDevices=devices,BlockedDevices=Blocked()};
 }
 public DeviceSettings Import(Pairing pairing){
  pairing.Validate();var devices=Devices().Where(p=>p.CertificateSha256!=pairing.CertificateSha256).Append(pairing).ToArray();
  return new DeviceSettings(pairing,false,false,devices,Blocked().Where(key=>key!=pairing.CertificateSha256).ToArray()).Normalize();
 }
 public DeviceSettings Select(string key){
  var pairing=Devices().SingleOrDefault(p=>p.CertificateSha256==key)??throw new ArgumentException("Device is not saved");
  var blocked=Blocked();return this with{Pairing=pairing,Paused=false,IdentityBlocked=blocked.Contains(key),BlockedDevices=blocked};
 }
}
