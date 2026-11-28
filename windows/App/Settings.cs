using System.Security.Cryptography;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text.Json;
using UsbBridge;
namespace UsbBridgeApp;
static class SettingsStore {
 public static readonly string DirectoryPath=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),"UsbBridge");
 static string FilePath=>Path.Combine(DirectoryPath,"settings.bin");
 public static readonly JsonSerializerOptions Json=new(){PropertyNamingPolicy=JsonNamingPolicy.CamelCase,PropertyNameCaseInsensitive=true};
 public static DeviceSettings Load() {
  if(!File.Exists(FilePath))return new();
  var clear=ProtectedData.Unprotect(File.ReadAllBytes(FilePath),null,DataProtectionScope.LocalMachine);
  try {return (JsonSerializer.Deserialize<DeviceSettings>(clear,Json)??throw new InvalidDataException()).Normalize();}finally{CryptographicOperations.ZeroMemory(clear);}
 }
 public static void Save(DeviceSettings settings) {
  var dir=Directory.CreateDirectory(DirectoryPath);var acl=new DirectorySecurity();acl.SetAccessRuleProtection(true,false);
  foreach(var sid in new[]{WellKnownSidType.LocalSystemSid,WellKnownSidType.BuiltinAdministratorsSid})acl.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier(sid,null),FileSystemRights.FullControl,InheritanceFlags.ContainerInherit|InheritanceFlags.ObjectInherit,PropagationFlags.None,AccessControlType.Allow));
  dir.SetAccessControl(acl);
  var clear=JsonSerializer.SerializeToUtf8Bytes(settings,Json);
  try{var encrypted=ProtectedData.Protect(clear,null,DataProtectionScope.LocalMachine);var temp=FilePath+".tmp";File.WriteAllBytes(temp,encrypted);File.Move(temp,FilePath,true);}finally{CryptographicOperations.ZeroMemory(clear);}
 }
}
record Command(string Action,Pairing? Pairing=null,string? DeviceKey=null);
record DeviceSummary(string Key,string Name,string Identifier,string Address,bool Selected);
record Status(string State,string? Name,bool Paused,bool IdentityBlocked,string Version="0.4.3",DeviceSummary[]? Devices=null,string? Error=null,UsbIpLatencySnapshot? UsbTraffic=null);
