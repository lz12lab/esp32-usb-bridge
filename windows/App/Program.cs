using System.ServiceProcess;
using System.Text.Json;
namespace UsbBridgeApp;
static class Program {
 [STAThread] static void Main(string[] args){
  if(args.Contains("--service")){ServiceBase.Run(new BridgeService());return;}
  using var mutex=new Mutex(true,@"Local\UsbBridge.Tray",out var first);if(!first)return;
  ApplicationConfiguration.Initialize();Application.Run(new Tray());
 }
}
sealed class Tray:ApplicationContext {
 readonly NotifyIcon icon=new(){Icon=Branding.Icon,Visible=true,Text="Lz12 USB Bridge"};
 readonly System.Windows.Forms.Timer timer=new(){Interval=3000};
 readonly ToolStripMenuItem statusItem=new("服务启动中…"){Enabled=false};readonly DeviceManagerForm manager;
 bool updating,busy,exiting;PairingForm? pairingForm;
 public Tray(){
  manager=new DeviceManagerForm(AddDevice,Command,Refresh);
  var menu=new ContextMenuStrip();menu.Items.Add("打开设备管理",null,(_,_)=>Open());menu.Items.Add(statusItem);menu.Items.Add(new ToolStripSeparator());
  menu.Items.Add("搜索并添加设备…",null,async(_,_)=>await AddDevice());menu.Items.Add("断开当前连接",null,async(_,_)=>await Command(new("pause")));
  menu.Items.Add("连接当前设备",null,async(_,_)=>await Command(new("resume")));menu.Items.Add("导出诊断…",null,async(_,_)=>await Export());
  menu.Items.Add("退出托盘（服务继续）",null,(_,_)=>ExitThread());icon.ContextMenuStrip=menu;
  icon.MouseClick+=(_,e)=>{if(e.Button==MouseButtons.Left)Open();};icon.DoubleClick+=(_,_)=>Open();
  timer.Tick+=async(_,_)=>await Refresh();timer.Start();Open();
 }
 void Open(){if(exiting)return;manager.Show();manager.WindowState=FormWindowState.Normal;manager.Activate();_ = Refresh();}
 void Busy(bool value){busy=value;if(!manager.IsDisposed)manager.SetBusy(value);}
 async Task Refresh(){
  if(updating||exiting)return;updating=true;
  try{var s=await ControlPipe.SendAsync(new("status"));if(exiting)return;manager.ShowStatus(s);statusItem.Text=(s.Name??"USB Bridge")+": "+Branding.State(s.State);var text="USB Bridge: "+Branding.State(s.State);icon.Text=text[..Math.Min(63,text.Length)];}
  catch(Exception e){if(!exiting){statusItem.Text="后台服务暂不可用";icon.Text="USB Bridge: 服务暂不可用";manager.ShowError(ServiceErrors.Describe(e));}}
  finally{updating=false;}
 }
 async Task Command(Command command){
  if(busy||exiting)return;Busy(true);
  try{var status=await ControlPipe.SendAsync(command);if(!exiting)manager.ShowStatus(status);}
  catch(Exception e){if(!exiting)MessageBox.Show(manager,ServiceErrors.Describe(e),"USB Bridge",MessageBoxButtons.OK,MessageBoxIcon.Warning);}
  finally{Busy(false);await Refresh();}
 }
 async Task AddDevice(){
  if(pairingForm!=null){pairingForm.Activate();return;}if(busy||exiting)return;Busy(true);
  try{
   await ControlPipe.SendAsync(new("status"));if(exiting)return;
   using var form=new PairingForm{Icon=Branding.Icon};pairingForm=form;
   DialogResult result;try{result=form.ShowDialog(manager);}finally{pairingForm=null;}
   if(result!=DialogResult.OK||form.Pairing==null)return;
   while(!exiting){
    try{var status=await ControlPipe.SendAsync(new("import",form.Pairing));if(!exiting){manager.ShowStatus(status);Open();}break;}
    catch(Exception e){if(exiting||MessageBox.Show(manager,"设备已按键确认，但保存失败。\n\n"+ServiceErrors.Describe(e)+"\n\n点击“重试”继续保存，无需再次按 BOOT。","USB Bridge",MessageBoxButtons.RetryCancel,MessageBoxIcon.Warning)!=DialogResult.Retry)break;}
   }
  }catch(Exception e){if(!exiting)MessageBox.Show(manager,ServiceErrors.Describe(e),"USB Bridge",MessageBoxButtons.OK,MessageBoxIcon.Warning);}
  finally{pairingForm=null;Busy(false);await Refresh();}
 }
 async Task Export(){
  try{Status? status=null;string? error=null;try{status=await ControlPipe.SendAsync(new("status"));}catch(Exception e){error=ServiceErrors.Describe(e);}
   if(exiting)return;using var dialog=new SaveFileDialog{Filter="JSON (*.json)|*.json",FileName="usbbridge-diagnostics.json"};
   if(dialog.ShowDialog(manager)==DialogResult.OK)await File.WriteAllTextAsync(dialog.FileName,JsonSerializer.Serialize(new{at=DateTimeOffset.UtcNow,status,error,os=Environment.OSVersion.VersionString,runtime=Environment.Version.ToString(),driverExpected="usbip-win2 0.9.8.1",note="No USB payloads or pairing secrets included"},new JsonSerializerOptions{WriteIndented=true}));
  }catch{if(!exiting)MessageBox.Show(manager,"诊断导出失败。","USB Bridge");}
 }
 protected override void ExitThreadCore(){exiting=true;pairingForm?.Close();timer.Stop();timer.Dispose();manager.Dispose();icon.Visible=false;icon.Dispose();base.ExitThreadCore();}
}
