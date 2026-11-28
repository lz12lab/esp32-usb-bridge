namespace UsbBridgeApp;
sealed class ServiceCommandException(string code):IOException("Service command failed") { public string Code{get;}=code; }
static class ServiceErrors {
 public static string Describe(Exception e)=>e switch {
  UnauthorizedAccessException=>"后台服务拒绝访问。请安装新版客户端修复通信权限。（IPC_ACCESS_DENIED）",
  OperationCanceledException=>"后台服务响应超时。请稍候重试；若持续出现，请重新运行安装程序。（IPC_TIMEOUT）",
  ServiceCommandException s=>s.Code switch {
   "SAVE_ACCESS_DENIED"=>"后台服务没有权限保存配置。（SAVE_ACCESS_DENIED）",
   "SAVE_CRYPTO_FAILED"=>"Windows 无法加密保存配对信息。（SAVE_CRYPTO_FAILED）",
   "INVALID_REQUEST"=>"设备信息无效或客户端与服务版本不一致。（INVALID_REQUEST）",
   _=>"后台服务读写失败，请重试。（SERVICE_IO_FAILED）"
  },
  _=>$"无法与后台服务完成通信，请重试或重新运行安装程序。（{e.GetType().Name} / 0x{e.HResult:X8}）"
 };
}
