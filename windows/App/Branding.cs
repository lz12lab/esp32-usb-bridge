namespace UsbBridgeApp;
static class Branding {
 public const string Studio="略知一二科技工作室";
 public static string Version=>typeof(Branding).Assembly.GetName().Version?.ToString(3)??"unknown";
 public static readonly Icon Icon=LoadIcon();
 static Icon LoadIcon(){using var stream=typeof(Branding).Assembly.GetManifestResourceStream("UsbBridge.brand.ico")??throw new InvalidOperationException("Missing application icon");using var icon=new Icon(stream);return (Icon)icon.Clone();}
 public static string State(string state)=>state switch {
  "Starting"=>"服务启动中",
  "Connected"=>"USB 已连接",
  "Paused"=>"已断开（手动）",
  "Connecting LAN"=>"正在通过局域网连接",
  "Connecting Tailnet"=>"正在通过 Tailscale 连接",
  "Device busy; retrying"=>"设备被占用，等待重连",
  "Disconnected; retrying"=>"连接中断，正在重试",
  "Install signed usbip-win2 0.9.8.1"=>"USB 驱动未就绪，请检查安装或重启 Windows",
  _=>state
 };
}
