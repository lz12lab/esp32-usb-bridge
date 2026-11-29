# ESP32 远程U盾加密狗传输器

**略知一二科技工作室** · ESP32-S3 固件 + Windows 客户端

将 U 盾、USB 加密狗等设备接到 ESP32-S3，通过局域网转发到 Windows，让电脑继续使用设备原厂驱动和业务软件。项目同时集成 ESP32 独立接入 Tailscale 的社区实现，目标是在无需额外网关的情况下提供远程访问。

> **当前是联调预发布版：Windows 0.4.3 / 固件 0.3.6 alpha。**
> 一款 HID U 盾已在此前版本中被银行页面识别，但识别仍需十几秒，尚未达到“无感”目标。固件 0.3.6 增加分段耗时诊断，已完成编译和主机测试，**尚未实机烧录验证**。独立 Tailscale 跨网传输也尚未完成端到端验收。

[下载安装包与固件](https://github.com/lz12lab/esp32-usb-bridge/releases) · [配网与按键配对](docs/provisioning.md) · [测试范围](docs/TESTING.md) · [更新记录](docs/CHANGELOG.md)

## Windows 直接下载

| 下载 | 用途 |
| --- | --- |
| **[Windows 一键固件烧录包（ZIP）](https://github.com/lz12lab/esp32-usb-bridge/releases/download/v0.4.3-fw0.3.6-alpha/Lz12-USB-Bridge-Firmware-0.3.6-Windows-x64.zip)** | 给 ESP32-S3 N16R8 烧录固件；完整解压后双击 **`Flash.cmd`**，选择串口即可，无需安装 Python |
| **[Windows 客户端安装包（EXE）](https://github.com/lz12lab/esp32-usb-bridge/releases/download/v0.4.3-fw0.3.6-alpha/Lz12-USB-Bridge-0.4.3-Setup-x64.exe)** | 在 Windows 10/11 x64 安装托盘客户端、后台服务和 USB/IP 驱动 |

[烧录包 SHA256](https://github.com/lz12lab/esp32-usb-bridge/releases/download/v0.4.3-fw0.3.6-alpha/Lz12-USB-Bridge-Firmware-0.3.6-Windows-x64.zip.sha256) · [安装包及原有资产 SHA256](https://github.com/lz12lab/esp32-usb-bridge/releases/download/v0.4.3-fw0.3.6-alpha/SHA256SUMS.txt) · [烧录详细说明](tools/windows-flasher/README.md)

## 能做什么

- **USB 请求转发**：ESP32 负责 USB 主机枚举、传输调度和网络收发，Windows 运行原厂驱动；不在 ESP32 上挂载 U 盘文件系统或处理 U 盾业务。
- **网页配网**：首次启动自动发射热点，网页扫描并选择 Wi-Fi，可配置 Tailscale 授权密钥。
- **按键配对**：Windows 搜索局域网内的桥接器，选择设备后短按 ESP32 的 BOOT 确认，无需配对文件或记忆配对码。
- **Windows 一键安装**：提供 EXE 安装包、后台服务和右下角托盘，可连接、断开、切换已保存的桥接器。
- **自动重连**：网络故障后退避重试；手动断开会保留暂停状态。网络重连相当于 USB 拔插，不自动重放认证操作。
- **加密连接与诊断**：使用配对凭据及固定证书指纹建立 TLS 隧道；内存耗时统计不记录 USB 业务载荷。

## 硬件与系统

| 项目 | 要求 |
| --- | --- |
| 开发板 | ESP32-S3 N16R8，16 MB Flash、8 MB PSRAM |
| USB 接口 | 原生 USB/OTG 口接外设；USB-to-UART 口用于供电、烧录及日志 |
| 外设供电 | USB Host 端必须能提供稳定的 5 V VBUS；按具体板卡原理图核对 |
| 网络 | 2.4 GHz Wi-Fi；先验证局域网，再验证 Tailscale |
| 电脑 | Windows 10/11 x64；仍需安装 U 盾或加密狗原厂驱动 |

不同板卡的 USB 供电电路不同。**不要根据其他板卡的图片直接短接焊盘**；Host 输出 5 V 时也不要再把该口接到另一台电脑的供电输出。双 Type-C 插座不代表有两个独立 USB Host 控制器。

## 快速开始

1. 下载上面的 **Windows 一键固件烧录包** 和 **Windows 客户端安装包**，核对对应 SHA256 校验值。
2. 按下节烧录固件，将外设接到已核对供电的原生 USB/OTG 口。
3. 首次上电连接热点 **`Lz12-USB-BRG`**，密码 **`lz123456`**，打开 **http://192.168.4.1**。
4. 扫描并选择 Wi-Fi，输入密码。需要跨网访问时填写 Tailscale Auth Key；留空仅使用局域网。保存并重启。
5. 在 Windows 双击 **`Lz12-USB-Bridge-0.4.3-Setup-x64.exe`** 安装；如提示重启则先重启。安装器包含固定版本的签名 USB/IP 驱动，客户端安装器本身尚未代码签名。
6. 打开右下角托盘图标，点击“搜索并添加设备”，选择设备；按提示在 60 秒内短按 BOOT 并松开，完成配对。
7. 先确认 Windows 和原厂软件能识别设备，再按自己的使用场景验收。跨网使用时，Windows 需要加入同一 Tailnet，并手动添加 ESP32 的 Tailnet IP。

后续重新配网：**长按 BOOT 5 秒**。RST/EN 仅用于普通复位。第一次配对应在可信网络中进行；U 盾原有 PIN、实体按键等要求仍然保留。

## 烧录固件

### Windows：解压后双击

1. 将 **`Lz12-USB-Bridge-Firmware-0.3.6-Windows-x64.zip`** 完整解压到新文件夹。
2. 使用数据线连接板卡的 **USB-to-UART / 串口** 插座，双击 **`Flash.cmd`**。
3. 根据列表选择串口编号或输入 `COM3` 这样的端口名称，随后自动检查并烧录。

工具已随包提供，无需安装 Python 或联网下载。脚本检查包内 SHA256、ESP32-S3 型号和 16 MB Flash；PSRAM 规格仍需自行确认。找不到串口时，检查数据线和板载 USB-UART 驱动；无法进入下载模式时，按住 BOOT、短按 RST，再松开 BOOT 后重试。完整步骤及失败处理见 [烧录包说明](tools/windows-flasher/README.md)。

此入口已通过主机脚本及打包测试，**尚未完成实际 Windows 烧录验收**。固件仍是上述 0.3.6 诊断版。

### macOS / Linux 或手动命令

原来的 `esp32-usb-bridge-fw0.3.6-alpha.zip` 仍提供手动烧录脚本。
准备 Python 3 与 esptool：

```powershell
python -m pip install esptool==5.1.0
```

解压固件 ZIP，进入其中的固件目录。Windows 将 `COM3` 换成开发板 USB-to-UART 串口：

```powershell
powershell -ExecutionPolicy Bypass -File .\flash.ps1 -Port COM3
```

macOS/Linux：

```sh
sh flash.sh /dev/你的串口设备
```

烧录脚本写入 bootloader、分区表和应用，不执行整片擦除；首次安装会替换原固件及分区布局，需确认板卡为 N16R8。升级前先关闭正在使用 USB 设备的软件，在客户端断开连接，并退出占用串口的监视工具。不要通过原生 OTG 口同时连接电脑和 USB 外设。

## 当前边界

- **一只 USB 外设直接接入、一台 Windows 独占使用**。可保存多个桥接器并切换；不支持 Hub 或多个 USB 同时挂载。
- USB 低速/全速，支持控制、批量、中断请求；**不支持等时传输**。不能承诺所有 U 盾、加密狗、摄像头或 USB 设备兼容。
- 单个 bulk 请求最多 1 MiB，超过 16 KiB 后分块提交；控制及中断请求仍受 16 KiB 上限约束。这是传输请求大小限制，不是文件大小限制。
- 独立 Tailscale 基于社区 **MicroLink**，不是官方 ESP32 客户端。已集成相关代码，跨网、直连/中继和长期稳定性仍需实测。
- **识别延迟尚未解决**。U 盘目录读取、单款 U 盾识别成功不代表银行登录、签名或交易已经验证。
- 当前通过串口更新固件，不提供在线 OTA。

已知结果与未测场景见 [测试范围](docs/TESTING.md)。问题反馈请提供型号、版本、连接方式及复现步骤；公开诊断前删除设备标识、网络地址、凭据、证书材料和账户信息。

## 从源码构建

固件使用 **ESP-IDF v5.5.2**，依赖版本记录在 `firmware/dependencies.lock`：

```sh
. /path/to/esp-idf-v5.5.2/export.sh
sh tools/build-firmware.sh
```

Windows 客户端使用 **.NET 10 SDK**，构建、安装器及依赖说明见 [Windows 文档](windows/README.md)。

主机回归需要 C/C++ 编译器、OpenSSL、Python 3、Node.js、.NET 10 和 Asio 头文件。先构建固件以准备托管依赖，并还原 .NET 项目：

```sh
dotnet restore windows/Tests
DOTNET=/path/to/dotnet sh tests/run.sh
```

自动化测试覆盖协议、生命周期和本机 TCP/TLS 等边界，不能替代实际 Windows 内核驱动与 USB 硬件测试。

## 目录与许可证

- `firmware/`：ESP-IDF 应用及保留原许可证的第三方组件。
- `windows/`：Windows 客户端、服务、安装器源码及固定驱动版本信息。
- `tests/`：主机回归测试。
- `docs/`：中文配置、测试范围及更新记录。
- `tools/`：构建、打包和诊断工具。

本项目原创文件使用 [MIT 许可证](LICENSE)。第三方组件保留各自许可证，来源及本地修改见 [THIRD_PARTY.md](THIRD_PARTY.md)。固件发布包附带第三方声明和对应源码；可重新构建、重新链接相关组件。使用时无需关闭 Windows 驱动签名验证。
