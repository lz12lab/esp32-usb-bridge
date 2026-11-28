using UsbBridge;
namespace UsbBridgeApp;
sealed class PairingForm:Form {
 readonly TextBox host=new(){PlaceholderText="未找到设备？手动输入 LAN / Tailscale IP"};
 readonly ListView devices=new(){View=View.Details,FullRowSelect=true,MultiSelect=false,HideSelection=false,Dock=DockStyle.Fill};
 readonly Label status=new(){AutoSize=true,MaximumSize=new Size(700,0)};
 readonly Button connect=new(){Text="连接所选设备 / IP",AutoSize=true},refresh=new(){Text="刷新搜索",AutoSize=true},cancel=new(){Text="取消配对",AutoSize=true,Enabled=false};
 readonly CancellationTokenSource lifetime=new();CancellationTokenSource? scan,pair;
 readonly System.Windows.Forms.Timer countdown=new(){Interval=250};DateTimeOffset deadline;
 bool closing,disposed;Task scanTask=Task.CompletedTask,pairTask=Task.CompletedTask;
 public Pairing? Pairing{get;private set;}
 public PairingForm(){
  Text="搜索 ESP32 USB Bridge";Width=790;Height=500;MinimumSize=new Size(650,450);StartPosition=FormStartPosition.CenterScreen;
  devices.Columns.Add("设备名称",210);devices.Columns.Add("设备标识",130);devices.Columns.Add("IP 地址",155);devices.Columns.Add("状态",110);
  var layout=new TableLayoutPanel{Dock=DockStyle.Fill,ColumnCount=1,RowCount=5,Padding=new Padding(16)};
  layout.RowStyles.Add(new(SizeType.Percent,100));for(int i=0;i<4;i++)layout.RowStyles.Add(new(SizeType.AutoSize));
  layout.Controls.Add(devices);host.Dock=DockStyle.Top;layout.Controls.Add(host);
  var actions=new FlowLayoutPanel{AutoSize=true,Dock=DockStyle.Top};actions.Controls.AddRange([refresh,connect,cancel]);layout.Controls.Add(actions);
  layout.Controls.Add(new Label{Text="首次配对请使用可信局域网。选择设备后，按提示短按 BOOT；不要长按。成功后自动保存并重连。",AutoSize=true,MaximumSize=new Size(700,0)});layout.Controls.Add(status);Controls.Add(layout);
  devices.SelectedIndexChanged+=(_,_)=>{if(devices.SelectedItems.Count==1)host.Text=((DiscoveredDevice)devices.SelectedItems[0].Tag!).Address;};
  refresh.Click+=(_,_)=>{scanTask=Search();};connect.Click+=(_,_)=>{pairTask=Connect();};cancel.Click+=(_,_)=>pair?.Cancel();
  countdown.Tick+=(_,_)=>{var seconds=Math.Max(0,(int)Math.Ceiling((deadline-DateTimeOffset.UtcNow).TotalSeconds));status.Text=seconds>0?$"请在 {seconds} 秒内短按所选设备 BOOT（约 0.1–1 秒），不要长按。":"等待设备返回确认结果…";};
  Shown+=(_,_)=>{scanTask=Search();};FormClosing+=(_,_)=>{closing=true;lifetime.Cancel();scan?.Cancel();pair?.Cancel();countdown.Stop();};
 }
 async Task Search(){
  if(scan!=null||pair!=null)return;
  using var operation=CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);scan=operation;refresh.Enabled=false;status.Text="正在搜索局域网设备…";devices.Items.Clear();
  try{var found=await DiscoveryClient.SearchAsync(operation.Token);if(closing)return;
   foreach(var d in found){var row=new ListViewItem(new[]{d.Name,d.Id,d.Address,d.State switch{"ready"=>"就绪","connected"=>"已连接",_=>"配对中"}}){Tag=d};devices.Items.Add(row);}
   status.Text=found.Count==0?"未找到设备。请检查同一局域网、防火墙或直接输入 IP。":"选择设备后点击连接；也可手动输入 IP。";
  }catch(OperationCanceledException){}catch(Exception){if(!closing)status.Text="搜索不可用，请手动输入 IP。";}
  finally{scan=null;if(!closing)refresh.Enabled=true;}
 }
 async Task Connect(){
  if(pair!=null)return;scan?.Cancel();
  using var operation=CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);pair=operation;
  connect.Enabled=host.Enabled=devices.Enabled=refresh.Enabled=false;cancel.Enabled=true;status.Text="正在连接设备…";
  var selected=devices.SelectedItems.Count==1?(DiscoveredDevice?)devices.SelectedItems[0].Tag:null;var address=host.Text.Trim();
  try{
   var paired=await PairingClient.PairAsync(address,()=>{if(closing||operation.IsCancellationRequested)return;deadline=DateTimeOffset.UtcNow.AddSeconds(60);status.Text="请在 60 秒内短按所选设备 BOOT，不要长按。";countdown.Start();},operation.Token);
   if(closing||operation.IsCancellationRequested)return;
   Pairing=selected?.Address==address?paired with{Name=selected.Name,DeviceId=selected.Id}:paired;DialogResult=DialogResult.OK;
  }catch(OperationCanceledException){if(!closing)status.Text="配对已取消，可重新选择设备。";}
  catch(Exception e){if(!closing)status.Text=e is ArgumentException or IOException?e.Message:"无法连接设备，请检查 IP、网络和固件版本。";}
  finally{if(!closing)countdown.Stop();pair=null;if(!closing){connect.Enabled=host.Enabled=devices.Enabled=refresh.Enabled=true;cancel.Enabled=false;}}
 }
 protected override void Dispose(bool disposing){if(disposing&&!disposed){disposed=true;closing=true;lifetime.Cancel();countdown.Dispose();_ = DisposeAfterOperations();}base.Dispose(disposing);}
 async Task DisposeAfterOperations(){try{await Task.WhenAll(scanTask,pairTask);}finally{lifetime.Dispose();}}
}
