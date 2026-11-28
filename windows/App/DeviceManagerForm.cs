namespace UsbBridgeApp;
sealed class DeviceManagerForm:Form {
 readonly ListView devices=new(){View=View.Details,FullRowSelect=true,MultiSelect=false,HideSelection=false,Dock=DockStyle.Fill};
 readonly Label status=new(){AutoSize=true,MaximumSize=new Size(760,0),Text="正在读取后台服务…"};
 readonly Button connect=new(){Text="连接 / 切换",AutoSize=true},disconnect=new(){Text="断开当前连接",AutoSize=true},add=new(){Text="搜索并添加设备",AutoSize=true};
 bool busy;Status? last;
 public DeviceManagerForm(Func<Task> addDevice,Func<Command,Task> command,Func<Task> refresh){
  Text="Lz12 USB Bridge · "+Branding.Studio;Icon=Branding.Icon;Width=850;Height=460;MinimumSize=new Size(740,400);StartPosition=FormStartPosition.CenterScreen;AutoScaleMode=AutoScaleMode.Font;
  devices.Columns.Add("设备名称",210);devices.Columns.Add("识别码",130);devices.Columns.Add("地址",145);devices.Columns.Add("连接状态",245);
  var layout=new TableLayoutPanel{Dock=DockStyle.Fill,ColumnCount=1,RowCount=5,Padding=new Padding(18)};
  layout.RowStyles.Add(new(SizeType.AutoSize));layout.RowStyles.Add(new(SizeType.Percent,100));for(var i=0;i<3;i++)layout.RowStyles.Add(new(SizeType.AutoSize));
  layout.Controls.Add(new Label{Text="我的 USB 桥接设备",AutoSize=true,Font=new Font(SystemFonts.MessageBoxFont!.FontFamily,14,FontStyle.Bold),Margin=new Padding(0,0,0,14)});
  layout.Controls.Add(devices);
  var actions=new FlowLayoutPanel{AutoSize=true,Dock=DockStyle.Fill,Margin=new Padding(0,12,0,8)};actions.Controls.AddRange([connect,disconnect,add]);layout.Controls.Add(actions);
  layout.Controls.Add(status);layout.Controls.Add(new Label{Text="关闭窗口后继续在右下角运行 · "+Branding.Studio+" · "+Branding.Version,AutoSize=true,ForeColor=SystemColors.GrayText,Margin=new Padding(0,16,0,0)});Controls.Add(layout);
  add.Click+=async(_,_)=>await addDevice();connect.Click+=async(_,_)=>await ConnectSelected(command);
  devices.DoubleClick+=async(_,_)=>await ConnectSelected(command);disconnect.Click+=async(_,_)=>await command(new("pause"));
  devices.SelectedIndexChanged+=(_,_)=>UpdateButtons();Shown+=async(_,_)=>await refresh();
  FormClosing+=(_,e)=>{if(e.CloseReason==CloseReason.UserClosing){e.Cancel=true;Hide();}};UpdateButtons();
 }
 async Task ConnectSelected(Func<Command,Task> command){if(busy||devices.SelectedItems.Count!=1)return;var device=(DeviceSummary)devices.SelectedItems[0].Tag!;await command(new("select",DeviceKey:device.Key));}
 public void SetBusy(bool value){busy=value;UpdateButtons();}
 public void ShowStatus(Status value){
  last=value;var key=devices.SelectedItems.Count==1?((DeviceSummary)devices.SelectedItems[0].Tag!).Key:null;
  devices.BeginUpdate();devices.Items.Clear();
  foreach(var d in value.Devices??[]){var row=new ListViewItem(new[]{d.Name,d.Identifier,d.Address,d.Selected?Branding.State(value.State):"已保存，未连接"}){Tag=d};devices.Items.Add(row);if(d.Key==key||(key==null&&d.Selected))row.Selected=true;}
  devices.EndUpdate();status.Text=(value.Devices?.Length??0)==0?"还没有设备，点击“搜索并添加设备”。":Branding.State(value.State);UpdateButtons();
 }
 public void ShowError(string message){last=null;status.Text=message;foreach(ListViewItem row in devices.Items)row.SubItems[3].Text="服务不可用，状态未知";UpdateButtons();}
 void UpdateButtons(){connect.Enabled=!busy&&last!=null&&devices.SelectedItems.Count==1;disconnect.Enabled=!busy&&last?.Name!=null&&!last.Paused;add.Enabled=!busy&&last!=null;}
}
