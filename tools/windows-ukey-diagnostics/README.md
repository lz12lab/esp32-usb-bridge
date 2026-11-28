# U 盾只读设备诊断

适用 Windows 10/11，目标为 `VID_096E&PID_A010`。

1. 将整个文件夹解压到可以写入的位置，不要直接在压缩包内运行。
2. 保持 U 盾通过 USB Bridge 连接，双击 **Run-Diagnostics.cmd**，按 **B**。
3. 等窗口显示 **Done**。结果是同目录的 `ukey-Bridge-时间戳-随机标识.json` 和 `.txt`。
4. 需要直插对照时，先正常断开 Bridge，再将同一只 U 盾直插电脑，重新运行并按 **D**。不确定连接方式可按 **U**。
5. 保留两种连接方式的 JSON/TXT 文件用于比较。每次运行生成新文件，不覆盖上次结果。

工具读取匹配设备及其子设备（包括 HID）的状态、ConfigManagerErrorCode、硬件 ID、服务名、驱动版本/提供方/INF，以及父子实例 ID。父设备只记录实例 ID，不沿父设备扩展收集其他设备。历史设备若被 Windows 返回，会保留 Present 状态，便于区分当前连接。

不需要管理员权限，不安装或修改驱动、不重启，不读取证书、PIN、凭据或 USB 业务数据，也不读取事件日志。设备实例 ID 可能包含设备序列号。报告只保存在本地，不自动上传。

CMD 优先通过 Sysnative 处理 32 位程序启动的情况，否则使用 System32 下的 Windows PowerShell。`ExecutionPolicy Bypass` 只作用于本次进程，不修改系统策略。若系统策略仍阻止运行或目录不可写，窗口会保留错误；不要为了运行它更改系统策略或提权。

`Partial` 表示某些查询不可用，具体操作及错误标识在 Issues 中；单个可选设备属性缺失不代表设备故障。`NoMatchingDevices` 表示 Windows 未返回目标设备，不能据此判断硬件损坏。

开发验证：`python3 verify-host.py /path/to/pwsh` 使用真实 PowerShell 解析器，并以受控 CIM/PnP 查询结果运行实际采集脚本，检查目标过滤、子设备/循环关系、错误码和驱动字段、UTF-8 输出、重复运行与查询失败。此验证不能替代 Windows 5.1、真实 PnP 提供程序和 CMD/Sysnative 双击实测。

查询字段依据 Microsoft 文档：[Win32_PnPEntity](https://learn.microsoft.com/en-us/windows/win32/cimwin32prov/win32-pnpentity)、[Get-PnpDeviceProperty](https://learn.microsoft.com/en-us/powershell/module/pnpdevice/get-pnpdeviceproperty)、[Win32_PnPSignedDriver](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/legacy/aa394354(v=vs.85))。
