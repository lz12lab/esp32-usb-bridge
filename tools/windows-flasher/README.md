# Windows 一键固件烧录包

ESP32 远程U盾加密狗传输器 · 略知一二科技工作室

适用：Windows 10/11 x64、ESP32-S3 N16R8（16 MB Flash / 8 MB PSRAM）。
内含固件 0.3.6 alpha 和 Espressif 官方 esptool 5.1.0 Windows 程序。
无需安装 Python，无需联网下载烧录工具，无需管理员权限。

## 使用

1. 将 ZIP 完整解压到一个新文件夹，不要在压缩包预览中直接运行。
2. 在 USB Bridge 中断开当前连接，关闭串口监视器。
3. 用支持数据传输的 USB 线，将板子的 USB-to-UART / 串口插座接到电脑。
   不是接 U 盘、U 盾的原生 USB/OTG 插座。
4. 双击 Flash.cmd。查看串口列表，按提示输入板卡的 COM 编号。
5. 脚本检查包内文件、ESP32-S3 型号及 16 MB Flash，然后自动烧录。
   显示成功后板卡自动重启；若仍在下载模式，松开 BOOT 后短按 RST。
6. 首次上电连接热点 Lz12-USB-BRG，密码 lz123456，浏览器打开 http://192.168.4.1。
   配置 Wi-Fi 后，安装 Windows 客户端并搜索、按 BOOT 确认配对。

写入范围：0x0 bootloader、0x8000 分区表、0x20000 应用。
不执行整片擦除。同一项目和分区布局升级时不写 NVS 配网/配对区域；
从其他固件切换会替换分区表，不能保证其原有数据可继续使用。
脚本检查 Flash 容量，不能自动验证 PSRAM 容量，请先确认板卡是 N16R8。

## 遇到问题

- 没有 COM 串口：换数据线、核对插座；在设备管理器检查串口设备。
  若缺少驱动，按板载 USB-UART 芯片型号，从开发板或芯片厂商安装对应驱动。
- 串口被占用：关闭串口监视器、其他烧录工具再重试。
- 一直 Connecting：按住 BOOT，短按并松开 RST，再松开 BOOT，然后重试。
- 提示型号/容量不符：本包只用于 ESP32-S3 N16R8，不要强制写入其他板卡。
- 提示校验失败：重新下载并解压整个 ZIP，不要混用不同版本的文件。
- 失败窗口会保留错误信息。再次运行 Flash.cmd 即可重试。
- 若组织策略禁止脚本运行，请联系管理员；不需要关闭杀毒或驱动签名验证。

烧录入口与自制客户端安装器尚未代码签名。
本包已检查文件完整性、脚本和失败处理，但尚未在实际 Windows 电脑上完成本包的烧录验收。
固件 0.3.6 是诊断联调版，尚未实机烧录；U 盾识别延迟与 Tailscale 跨网验收状态未改变。

## 许可证和源码

Flash.cmd、Flash.ps1、Flash.Core.ps1 是可查看修改的入口源码，按项目 MIT 许可证提供。
烧录工具 esptool.exe 来自 Espressif 官方 v5.1.0，未作修改，按 GPL-2.0-or-later 提供。
tools/esptool/LICENSE、README.md 保留上游声明；sources/esptool-v5.1.0-source.tar.gz
提供同版本上游源码和构建脚本。sources/dependencies.json 记录下载来源与 SHA256。
固件各组件的许可证保留在 licenses/firmware 下。

项目源码、构建方法与固件对应源码：
https://github.com/lz12lab/esp32-usb-bridge
https://github.com/lz12lab/esp32-usb-bridge/releases/tag/v0.4.3-fw0.3.6-alpha

## 开发者重新打包

按 dependencies.json 下载三个固定文件，在仓库根目录运行：

    python3 tools/package-windows-flasher.py --firmware-bundle 固件ZIP --esptool 官方WindowsZIP --esptool-source 对应源码tar.gz

会生成 releases/Lz12-USB-Bridge-Firmware-0.3.6-Windows-x64.zip 及 .zip.sha256。
打包器核对固定哈希，拒绝覆盖已有输出，不扫描私人诊断或配对资料。
