using System.ServiceProcess;
using System.Net.Sockets;
using UsbBridge;
namespace UsbBridgeApp;
sealed class BridgeService:ServiceBase {
 readonly CancellationTokenSource shutdown=new();Task? task;BridgeRuntime? runtime;
 public BridgeService(){ServiceName="UsbBridge";CanStop=true;CanHandlePowerEvent=true;AutoLog=false;}
 protected override void OnStart(string[] args){runtime=new BridgeRuntime();task=runtime.RunAsync(shutdown.Token);_ = task.ContinueWith(_=>{if(!shutdown.IsCancellationRequested)Environment.Exit(1);},TaskContinuationOptions.OnlyOnFaulted);}
 protected override void OnStop(){RequestAdditionalTime(45000);shutdown.Cancel();runtime?.Interrupt();try{task?.Wait(TimeSpan.FromSeconds(40));}catch(AggregateException){} }
 protected override bool OnPowerEvent(PowerBroadcastStatus status){if(status is PowerBroadcastStatus.ResumeAutomatic or PowerBroadcastStatus.ResumeSuspend or PowerBroadcastStatus.Suspend)runtime?.Interrupt();return true;}
}
sealed class BridgeRuntime {
 readonly UsbIpLatencyDiagnostics usbTraffic=new();
 readonly object gate=new();DeviceSettings settings;string state="Starting";CancellationTokenSource? current;readonly SemaphoreSlim changed=new(0,1);
 public BridgeRuntime(){try{settings=SettingsStore.Load();}catch{settings=new(null,true);state="配置无法读取，请重新添加设备";}}
 public void Interrupt(){lock(gate){current?.Cancel();if(changed.CurrentCount==0)changed.Release();}}
 public Status Handle(Command command){lock(gate){
  DeviceSettings next=command.Action switch {
   "status"=>settings,
   "pause"=>settings with{Paused=true},
   "resume"=>settings with{Paused=false},
   "import"=>settings.Import(command.Pairing??throw new ArgumentException("Pairing required")),
   "select"=>settings.Select(command.DeviceKey??throw new ArgumentException("Device required")),
   _=>throw new ArgumentException("Unknown action")
  };
  if(command.Action!="status"){
   // Commit only after durable save; a failed write must not change the live session.
   SettingsStore.Save(next);settings=next;
   state=settings.Paused?"正在断开…":"正在连接 / 切换…";Interrupt();
  }
  return new(state,settings.Pairing?.Name,settings.Paused,settings.IdentityBlocked,
   Version:typeof(BridgeRuntime).Assembly.GetName().Version?.ToString(3)??"unknown",
   Devices:settings.Devices().Select(p=>new DeviceSummary(p.CertificateSha256,p.Name,
    p.DeviceId.Length>0?p.DeviceId:p.CertificateSha256[..12].ToUpperInvariant(),
    p.LanHost.Length>0?p.LanHost:p.TailnetHost,p.CertificateSha256==settings.Pairing?.CertificateSha256)).ToArray(),
   UsbTraffic:usbTraffic.Snapshot());
 }}
 void State(string value,DeviceSettings snapshot){lock(gate){if(settings.Pairing==snapshot.Pairing&&settings.Paused==snapshot.Paused)state=value;}}
 public async Task RunAsync(CancellationToken ct){
  using var stop=CancellationTokenSource.CreateLinkedTokenSource(ct);
  var ipc=ControlPipe.ServeAsync(this,stop.Token);var loop=ConnectLoop(stop.Token);
  try{await await Task.WhenAny(ipc,loop);}finally{stop.Cancel();Interrupt();try{await Task.WhenAll(ipc,loop);}catch(OperationCanceledException){}}
 }
 async Task ConnectLoop(CancellationToken ct){var retry=new RetryPolicy();
  while(!ct.IsCancellationRequested){DeviceSettings snapshot;lock(gate){snapshot=settings;current=CancellationTokenSource.CreateLinkedTokenSource(ct);}
   var token=current.Token;
   try {
    if(snapshot.Pairing==null||snapshot.Paused||snapshot.IdentityBlocked){State(snapshot.IdentityBlocked?"配对已失效，请重新添加设备并短按 BOOT 确认":snapshot.Paused?"Paused":"请搜索并添加设备，短按 BOOT 确认",snapshot);await changed.WaitAsync(ct);continue;}
    var path=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"USBip","usbip.exe");
    await new BridgeSession(new UsbIpCli(path),diagnostics:usbTraffic).RunAsync(snapshot.Pairing,value=>State(value,snapshot),token);
   }catch(IdentityException){lock(gate){if(settings.Pairing==snapshot.Pairing){var blocked=settings with {IdentityBlocked=true};SettingsStore.Save(blocked);settings=blocked;}}State("配对已失效，请重新添加设备并短按 BOOT 确认",snapshot);}
   catch(FileNotFoundException){State("Install signed usbip-win2 0.9.8.1",snapshot);await WaitChangeOrDelay(TimeSpan.FromSeconds(60),ct);}
   catch(OperationCanceledException)when(token.IsCancellationRequested){}
   catch(Exception e)when(e is IOException or SocketException or InvalidOperationException){State(e is ConnectionFailure failure?failure.Diagnostic:e is DeviceBusyException?"Device busy; retrying":"Disconnected; retrying",snapshot);await WaitChangeOrDelay(retry.NextDelay(),ct);}
   finally{lock(gate){current.Dispose();current=null;}}
  }
 }
 async Task WaitChangeOrDelay(TimeSpan delay,CancellationToken ct){await changed.WaitAsync(delay,ct);}
}
