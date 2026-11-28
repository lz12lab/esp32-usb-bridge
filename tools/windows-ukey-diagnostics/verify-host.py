#!/usr/bin/env python3
"""Run the real collector with only Windows CIM/PnP calls substituted.

Usage: python3 verify-host.py /path/to/pwsh
This validates filtering, descendant traversal, output, and failure handling;
it does not validate Windows providers or CMD/Sysnative execution.
"""
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
pwsh = sys.argv[1] if len(sys.argv) > 1 else "pwsh"
collector = root / "Collect-UKeyDiagnostics.ps1"
if not collector.exists():
    raise SystemExit("FAIL: collector missing; target-only reports cannot be produced")

fixture = r"""
function Get-CimInstance {
    param($ClassName, $Filter, $ErrorAction)
    if ($ClassName -eq 'Win32_PnPEntity') {
        if ($Filter -like '*LIKE*') {
            return @(
                [pscustomobject]@{DeviceID='USB\VID_096E&PID_A010\ROOT';PNPDeviceID='USB\VID_096E&PID_A010\ROOT';Name='Target token';Present=$true;Status='OK';ConfigManagerErrorCode=0;Service='usbccgp';HardwareID=@('USB\VID_096E&PID_A010');PNPClass='USB'},
                [pscustomobject]@{DeviceID='USB\VID_DEAD&PID_BEEF\UNRELATED';PNPDeviceID='USB\VID_DEAD&PID_BEEF\UNRELATED';Name='DO-NOT-COLLECT';Present=$true}
            )
        }
        if ($Filter -notlike '*HID*') { throw 'unexpected or unscoped PnP query' }
        return [pscustomobject]@{DeviceID='HID\TOKEN_CHILD\COL01';PNPDeviceID='HID\TOKEN_CHILD\COL01';Name='Target HID';Present=$true;Status='Error';ConfigManagerErrorCode=28;Service='HidUsb';HardwareID=@('HID\TOKEN_CHILD');PNPClass='HIDClass'}
    }
    if ($ClassName -ne 'Win32_PnPSignedDriver' -or $Filter -notlike 'DeviceID = *') {
        throw 'unexpected or unscoped driver query'
    }
    return [pscustomobject]@{DeviceID='matching';DeviceName='Token driver';DriverVersion='1.2.3.4';DriverProviderName='Vendor';InfName='oem7.inf';DriverDate=[datetime]'2025-01-02';IsSigned=$true}
}
function Get-PnpDevice {
    param($InstanceId, $ErrorAction)
    if ($InstanceId -like '*UNRELATED*') { throw 'unrelated device was queried' }
    return [pscustomobject]@{InstanceId=$InstanceId;Class='HIDClass';FriendlyName='Target PnP';Status='ERROR';Problem=28}
}
function Get-PnpDeviceProperty {
    param($InstanceId, $KeyName, $ErrorAction, $ErrorVariable)
    if ($InstanceId -like '*ROOT') {
        return @(
            [pscustomobject]@{KeyName='DEVPKEY_Device_Children';Data=@('HID\TOKEN_CHILD\COL01')},
            [pscustomobject]@{KeyName='DEVPKEY_Device_Parent';Data='USB\ANCESTOR_REFERENCE_ONLY'},
            [pscustomobject]@{KeyName='DEVPKEY_Device_IsPresent';Data=$true}
        )
    }
    return @(
        [pscustomobject]@{KeyName='DEVPKEY_Device_Parent';Data='USB\VID_096E&PID_A010\ROOT'},
        [pscustomobject]@{KeyName='DEVPKEY_Device_Children';Data=@('USB\VID_096E&PID_A010\ROOT')},
        [pscustomobject]@{KeyName='DEVPKEY_Device_ProblemCode';Data=28}
    )
}
& $args[0] -ConnectionMode Bridge
"""
with tempfile.TemporaryDirectory(prefix="ukey-diagnostics-") as folder:
    folder = Path(folder)
    copy = folder / collector.name
    shutil.copy2(collector, copy)
    harness = folder / "fixture.ps1"
    harness.write_text(fixture, encoding="utf-8")
    # Parser checks the shipped source, not a transformed copy.
    parser = "$tokens=$null;$errors=$null;[void][System.Management.Automation.Language.Parser]::ParseFile($args[0],[ref]$tokens,[ref]$errors);if($errors.Count){$errors|Out-String|Write-Error;exit 1}"
    parse_file = folder / "parse.ps1"
    parse_file.write_text(parser, encoding="utf-8")
    subprocess.run([pwsh, "-NoLogo", "-NoProfile", "-File", str(parse_file), str(copy)], check=True)
    for _ in range(2):
        subprocess.run([pwsh, "-NoLogo", "-NoProfile", "-File", str(harness), str(copy)], check=True)
    reports = sorted(folder.glob("ukey-Bridge-*.json"))
    assert len(reports) == 2, "repeated collection overwrote an earlier report"
    for report_path in reports:
        raw = report_path.read_text(encoding="utf-8-sig")
        report = json.loads(raw)
        assert report["ConnectionMode"] == "Bridge"
        assert report["DeviceCount"] == 2, "child missing, cycle duplicated, or unrelated device included"
        assert "DO-NOT-COLLECT" not in raw and "VID_DEAD" not in raw
        devices = {device["InstanceId"]: device for device in report["Devices"]}
        hid = devices[r"HID\TOKEN_CHILD\COL01"]
        assert hid["ConfigManagerErrorCode"] == 28
        assert hid["ParentInstanceId"] == r"USB\VID_096E&PID_A010\ROOT"
        assert hid["Drivers"][0]["DriverVersion"] == "1.2.3.4"
        assert report_path.with_suffix(".txt").exists()
    # Denied/missing providers must still leave a readable partial report.
    denied = folder / "denied.ps1"
    denied.write_text("function Get-CimInstance { throw 'access denied' }; & $args[0] -ConnectionMode Direct", encoding="utf-8")
    subprocess.run([pwsh, "-NoLogo", "-NoProfile", "-File", str(denied), str(copy)], check=True)
    partial = json.loads(next(folder.glob("ukey-Direct-*.json")).read_text(encoding="utf-8-sig"))
    assert partial["DeviceCount"] == 0 and partial["Issues"], "query failure was silently reported as success"
    assert partial["CollectionStatus"] == "Partial"
print("PASS: PowerShell parsing; target-only collection, HID descendants/cycles, driver/error fields, timestamped UTF-8 reports, and denied-provider partial output")
