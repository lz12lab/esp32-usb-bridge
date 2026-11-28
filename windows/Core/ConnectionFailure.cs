using System.ComponentModel;
namespace UsbBridge;
public sealed class DriverCommandException(string operation,int? exitCode,string reason):IOException("USB driver command failed") {
 public string Operation{get;}=operation;
 public int? ExitCode{get;}=exitCode;
 public string Reason{get;}=reason;
}
public sealed class ConnectionFailure(string stage,Exception cause):IOException("USB connection failed",cause) {
 public string Stage{get;}=stage;
 public string Diagnostic {
  get {
   var step=Stage switch{"listener"=>"本机转发端口","driver-cleanup"=>"清理 Windows USB 驱动连接","network"=>"连接 ESP32","driver-attach"=>"挂载 USB 设备","monitor"=>"维持 USB 连接",_=>"释放 USB 连接"};
   var code=InnerException switch {
    DriverCommandException d=>$"usbip {d.Operation} / {d.Reason}"+(d.ExitCode is int n?$" / exit={n}":""),
    System.Net.Sockets.SocketException s=>$"Socket={s.SocketErrorCode}",
    Win32Exception w=>$"Win32={w.NativeErrorCode}",
    _=>$"{InnerException?.GetType().Name} / 0x{InnerException?.HResult:X8}"
   };
   return $"{step}失败（{code}），正在重试";
  }
 }
}
