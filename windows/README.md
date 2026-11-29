# Windows USB Bridge 客户端

面向 Windows 10/11 x64 的 .NET 10 后台服务和托盘程序。Windows 服务连接 ESP32 的 TLS 3241，经配对校验后将 USB/IP 转发到 `127.0.0.1:3240`，由 **usbip-win2** 的虚拟 USB 导入驱动挂载。不是 usbipd-win。

## 构建与测试

安装 .NET 10 SDK，在本目录运行：

```powershell
dotnet run --project Tests -c Release
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
```

构建脚本生成 `UsbBridge-0.4.3-win-x64.zip`，内含自包含 Windows x64 程序、安装/卸载脚本、依赖锁定文件、许可证和 SHA256 清单。客户端程序和脚本当前未 Authenticode 签名；这是开发验收包，不冒充已签名正式发行版。正式发布可用组织代码签名证书签署 `app/UsbBridge.exe`，再重新生成校验清单。

跨平台核心集成测试不依赖测试 NuGet 框架，通过真实 TCP/TLS 连接测试 pin、认证、分片、字节透传、取消、路由回退和会话清理。WindowsForms、SCM、DPAPI、命名管道 ACL、驱动运行需要在 Windows 实测。

## 安装（单个 EXE）

[下载 Windows 0.4.3 客户端安装包](https://github.com/lz12lab/esp32-usb-bridge/releases/download/v0.4.3-fw0.3.6-alpha/Lz12-USB-Bridge-0.4.3-Setup-x64.exe) · [下载 ESP32 Windows 一键烧录包](https://github.com/lz12lab/esp32-usb-bridge/releases/download/v0.4.3-fw0.3.6-alpha/Lz12-USB-Bridge-Firmware-0.3.6-Windows-x64.zip)

1. 双击 **Lz12-USB-Bridge-0.4.3-Setup-x64.exe**，允许 Windows 管理员授权，点击“安装”。
2. 安装器内置客户端、固定版本 USBip 驱动和驱动所需运行库；不需要解压、下载依赖或手动运行 PowerShell。
3. 若提示重启，先重启 Windows。桌面/开始菜单均有“Lz12 USB Bridge”入口，后台服务和托盘在以后自动启动。
4. 客户端打开设备管理窗口，点击“搜索并添加设备”，选择设备标识，按提示在 60 秒内短按 ESP32 的 BOOT。无需配对码或文件。
5. 单击右下角图标打开设备列表，选择设备后“连接 / 切换”，或“断开当前连接”。断开后不会自行重连；已保存设备切换无需再次按键。关闭窗口隐藏到托盘。软件署名：略知一二科技工作室。

更新版本也可直接运行安装器，旧客户端会自动停止，配对设置保留。卸载从 Windows“已安装的应用”中选择 Lz12 USB Bridge；配对数据及共享 USBip 驱动保留，USBip 可单独卸载。U 盾原厂驱动仍由厂商提供。

安装器检查内置驱动 SHA256 和 Windows Authenticode，不关闭驱动签名验证。安装器本身尚未 Authenticode 签名；Windows 可能提示“未知发布者”，这不代表驱动签名被绕过。安装错误日志位于 `%ProgramData%/UsbBridge/SetupLogs/latest.log`。

跨网使用时 Windows 加入同一 Tailnet，手动输入 ESP32 的 Tailscale IP；新的配对仍需设备端短按 BOOT。已保存的连接正常重连不再按键。首次按键配对需可信网络，不能将未认证的发现列表视为身份认证。设备清除已配对电脑后需重新配对。

安装器增加按程序、LocalSubnet 和 UDP 源端口 3242 限定的发现回复防火墙规则，卸载时删除。访客隔离或跨网会阻断广播，保留手动 IP 入口。

### 从源码生成安装器

先发布客户端（`scripts/build.ps1` 或 `scripts/build.sh`），安装 NSIS 3.13 和 Python 3，再使用 `driver-lock.json` 指定的驱动文件：

```text
python Installer/build-installer.py --driver /path/to/USBip-0.9.8.1-x64.exe
pwsh -NoProfile -File Installer/test-policy.ps1
```

构建拒绝错误驱动哈希；生成 EXE 和 SHA256 文件。开发 ZIP/独立脚本保留作调试用途，用户安装入口是 EXE。

## 控制与恢复

- “断开当前连接”持久化暂停状态，直到再次点击连接。托盘退出不影响服务。
- 身份或令牌错误会持久化阻断自动连接；恢复按钮不能绕过，必须重新选择设备并按 BOOT 配对。
- 网络故障按 1、2、4、8、16、32、60 秒退避，之后最多每 60 秒再试；每次先清理旧挂载。重启/恢复使用同一会话逻辑。
- TCP keepalive 为 20 秒空闲、5 秒间隔、3 次探测，帮助发现半开连接；实际故障检测时延受 Windows TCP 栈影响。
- 服务只清理其保留的 `127.0.0.1:3240` 导入端口，不对其他远端执行 detach-all。请不要用上游 GUI 把这个端点设为 persistent。
- 此客户端保留 loopback 3240，不能和另一个 USB/IP 监听服务共用。默认一次只接受一个驱动导入连接，双向各 16 KiB 流缓冲。
- 托盘“导出诊断”导出状态、版本、OS、时间及有界的USB请求耗时/错误统计，不导出令牌、证书内容、私钥或USB数据载荷。
- 卸载运行 `./uninstall.ps1`；添加 `-RemovePairing` 同时删除配对。不自动删除 usbip-win2 和厂商驱动。

## 权限和信任边界

凭据通过 DPAPI LocalMachine 加密，配置目录 `%ProgramData%/UsbBridge` 的 ACL 仅 SYSTEM 和管理员可访问。托盘通过长度受限、超时受限的本地命名管道控制服务；ACL 允许 SYSTEM、管理员、**本机交互式用户**，显式拒绝 Network SID。普通交互式用户可以暂停、恢复或添加新配对，但不能读取已有令牌。此版本面向单用户可信 Windows 工作站，不提供多用户独占授权。回环 USB/IP 端口同样信任本机进程；本机管理员/恶意交互式软件不在隔离边界之内。

TLS 使用已配对证书 DER 的固定 SHA256 身份，不依赖公网 CA 或 DNS 名称；严格 pin 匹配后才发送 `UBR1` + 64 ASCII token，收到四字节 `OKAY` 才透传。`FAIL` 永久阻断至重新配对，`BUSY` 显示占用并重试。任何 TLS 认证异常均 fail closed。

0.4.2 引入USB/IP控制短返回兼容处理：旧版 usbip-win2 会对控制 IN 设置 `URB_SHORT_NOT_OK`，导致部分 HID U 盾实际成功返回较短数据时被判失败。客户端按完整请求帧仅清除 EP0 IN 的这个标志，其他请求字段和业务字节保持原样；设备返回的错误不改写。依据上游 [issue #203](https://github.com/vadimgrn/usbip-win2/issues/203) 与 [c001d4f 修复](https://github.com/vadimgrn/usbip-win2/commit/c001d4f1c7b682d4b67adbff57d4976d3705b802)。该版本配合固件0.3.3已实测可识别当前U盾，识别速度仍未达标。

0.4.3 保留上述行为，给现有诊断导出增加被动计时；发布组合使用诊断固件0.3.6与签名驱动0.9.8.1；0.3.6尚未实机烧录。复现识别慢后，右键托盘图标选择“导出诊断…”，保存JSON。RTT统计从请求准备转发到完整远端响应被客户端读入，包含网络和远端处理，不包括最后的驱动/浏览器处理。最近最多12个有活动的10秒窗口保留在内存，空闲不覆盖最后的业务窗口；重启服务后清空。诊断异常或遇到无法识别的帧时停止统计，原始转发继续。本版本用于定位延迟，不代表已经修复提速。

## 上游 CLI 核对

源代码核对 commit `55e1fa7f0c2157017b02dc1f3236e98169a535e4`（v.0.9.8.1）：

```text
usbip.exe attach -r 127.0.0.1 -b 1-1 --once --terse
usbip.exe port
usbip.exe attach -r 127.0.0.1 -b 1-1 --stop
usbip.exe detach -p <port>
```

`--once` 防止初次失败后驱动自行启动重试，掉线后驱动仍可能重试，所以清理会在 detach 前后执行有目标的 `--stop`。不会使用全局 `--stop-all` 或 `detach --all`。上游 `port` 输出中的 `usbip://127.0.0.1:3240/<bus>` 用来限定归属。命令通过参数数组调用，不通过 shell 插值。

## 验收边界

开发主机已运行核心 TCP/TLS 测试并交叉编译 Windows x64 自包含程序。实际联调中，Windows 已安装客户端并通过局域网读取一只 U 盘的文件目录、识别一款 HID U 盾；该 U 盾识别仍需十几秒，性能问题未解决。尚未验证银行登录/签名/交易、Tailscale 跨网、休眠恢复、20 次断网/拔插或长期稳定性，也不能据此承诺其他设备兼容。固件0.3.6只有编译和主机测试结果，尚未实机烧录。详见 [测试范围](../docs/TESTING.md)。自动重挂等同拔插，不能恢复已中断的认证交易，也不重放认证请求。
