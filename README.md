# TaskbarBattery

Windows 任务栏电量条。紧挨通知区显示设备图标和百分比，充电时在数字旁画闪电。

当前只读这三台设备：

| 设备 | 接口 | 读法 |
|---|---|---|
| Ninjutso Sora V3 | 接收器 `093A:EB02`，有线 `093A:E010` | feature report `0x06`，电量命令 `0x12`，充电命令 `0x11`，数值在第 8 字节 |
| DualSense | `054C:0CE6`，USB 或蓝牙 | USB 报文 `0x01` 第 53 字节；蓝牙完整报文 `0x31` 第 54 字节。低 4 位是 0–10 档 |
| Xbox 手柄 | 官方手柄（`045E`，不含 Xbox 360） | `Windows.Gaming.Input` 的毫瓦时；没有精确值时用 XInput 的四档 |

蓝牙 DualSense 的短报文里没有电量。程序默认会读一次 feature report `0x05`，手柄随后改发完整报文，任务栏才能出数字。这一下会让部分游戏收不到输入，直到手柄关机再开。不想这样，把 `%LOCALAPPDATA%\TaskbarBattery\config.json` 里的 `dualsenseBluetoothBattery` 改成 `false`。

鼠标睡着时保留最近一次电量。右键任务栏上的条子或托盘图标：

- 显示：图标、紧凑百分比、紧凑电量条、环形、托盘百分比、托盘设备图标
- 休眠变淡、百分号、品牌色（DualSense 蓝、Xbox 绿）、文字底色、已断开的设备
- 正在播放、麦克风状态、主屏幕或所有屏幕
- 低电量通知、刷新间隔、拖动条子后可恢复到通知区左侧
- 电量历史、设备面板、应用音量
- 麦克风快捷键 Ctrl+Alt+Shift+M，扬声器 Ctrl+Alt+Shift+D
- 空闲断开蓝牙手柄（默认关）

左键点某个设备打开它的电量历史。滚轮调节主音量。设置在 `%LOCALAPPDATA%\TaskbarBattery\config.json`。开机启动写在 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\TaskbarBattery`。

## 安装

把 `dist\TaskbarBattery-1.0.0-Setup.exe` 发给别人。安装包不带 .NET 运行时。对方已经装过 .NET 8 桌面运行时就直接装；没有的话，安装过程会下载官方运行时（这一下要管理员）。默认装到 `%LOCALAPPDATA%\Programs\TaskbarBattery`，向导里可以改路径，不需要管理员。开始菜单有「任务栏电量」，桌面快捷方式默认创建。装完会启动，并写入当前用户的开机启动。卸载会删掉开机启动项，`%LOCALAPPDATA%\TaskbarBattery` 里的设置和电量历史留着。

需要 64 位 Windows 10 2004（10.0.19041）或更新，包括 Windows 10 22H2 和 Windows 11。

## 构建

```powershell
dotnet publish -c Release -r win-x64 --self-contained false -p:PublishSingleFile=true -o E:\Projects\taskbar-battery\publish
```

这是本机调试用的，依赖已安装的 .NET 8 桌面运行时。运行 `E:\Projects\taskbar-battery\publish\TaskbarBattery.exe`。`--once` 把当前读数打到控制台和 `%LOCALAPPDATA%\TaskbarBattery\status.json`，然后退出。

安装包：

```powershell
powershell -ExecutionPolicy Bypass -File E:\Projects\taskbar-battery\installer\build.ps1
```

需要 [Inno Setup 6](https://jrsoftware.org/isdl.php)。产物是 `dist\TaskbarBattery-1.0.0-Setup.exe`。
