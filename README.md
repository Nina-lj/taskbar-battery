# 任务栏电量

Windows 任务栏上的电量条。贴在通知区左边，每个设备一个图标加百分比。充电时数字旁是闪电，充满后是对勾。低电量（20% 及以下）数字变红。睡着的设备变淡，保留上一次读数。

左键点某个设备打开它的电量历史。右键是菜单，点到窗口外面会关掉。滚轮改主音量。可以把条子拖到任务栏上别的位置。

## 能读哪些设备

鼠标、键盘、耳机、手柄。连接方式不限：蓝牙、2.4 GHz 接收器、有线。

读取用的是 [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor) 1.1.4 的全部驱动，程序直接运行同目录下的 `BatteryHub.exe --json`，协议没有改写。覆盖范围和那个仓库一致，包括：

- 罗技（Unifying、Bolt、Lightspeed、蓝牙 HID++）、雷蛇、赛睿、海盗船、HyperX、Glorious
- 索尼（DualSense、INZONE、WH / WF 耳机）、JBL、三星 Galaxy Buds、苹果 AirPods / Beats
- 8BitDo、GameSir、飞智，以及一批国产鼠标、键盘、耳机的接收器协议
- Windows 已经记下电量的已配对蓝牙设备
- `headsetcontrol.exe` 能认出的耳机（这个文件和 `BatteryHub.exe` 放在一起）

设备自己不上报电量时，这里也没有数。2.4 GHz 接收器不是蓝牙，但只要 BatteryHub 有对应协议，一样会显示。

**AirPods / Beats。** 配对后就能读，不用额外驱动。数字来自耳机的蓝牙广播，精度是 10% 一档，放在充电盒里也能收到。任务栏上显示两只耳机里较低的那一只。右键菜单和托盘提示里有三份：左耳、右耳、盒子。要 1% 精度，得另外安装 `NTPodsAAP`、`PodPilotAap` 或 `MagicAAP`。Windows 不允许普通程序打开 AirPods 的那条 L2CAP，所以这个驱动不在安装包里。

**Ninjutso Sora V3** 不在 BatteryHub 的型号表里，单独读。接收器 `093A:EB02`，有线 `093A:E010`。feature report `0x06`，电量命令 `0x12`，充电命令 `0x11`，数值在第 8 字节。

手柄要按一下 PS / Xbox 键，游戏手柄接口才会出现，否则读不到。

## 界面

右键菜单可以改这些：

- 样式：图标、紧凑百分比、紧凑电量条、环形、托盘百分比、托盘图标
- 休眠变淡、百分号、品牌色、文字底色、显示已断开的设备
- 正在播放、麦克风状态、主屏或所有屏幕
- 低电量通知、充满通知、刷新间隔
- 电量历史、设备面板、应用音量
- 麦克风快捷键 Ctrl+Alt+Shift+M，扬声器 Ctrl+Alt+Shift+D
- 空闲断开蓝牙手柄，默认关

设置在 `%LOCALAPPDATA%\TaskbarBattery\config.json`。电量历史是同目录的 `battery_history.tsv`。开机启动是 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\TaskbarBattery`。

## 系统

64 位 Windows 10 2004（10.0.19041）或更新，包括 Windows 10 22H2 和 Windows 11。不支持 32 位，不支持 Windows 10 1909 及更早。

需要 [.NET 8 桌面运行时](https://dotnet.microsoft.com/download/dotnet/8.0)。安装包发现没有这个运行时就下载安装，这一步要管理员。程序本身按当前用户安装，不需要管理员。

## 安装

安装包不放在仓库里。构建之后得到 `dist\TaskbarBattery-1.0.0-Setup.exe`。

向导可以选择目录，默认 `%LOCALAPPDATA%\Programs\TaskbarBattery`。开始菜单有「任务栏电量」。桌面快捷方式默认勾选。装完启动，并写入当前用户的开机启动。卸载删掉开机启动项。`%LOCALAPPDATA%\TaskbarBattery` 里的设置和历史留着。

## 构建

```powershell
powershell -ExecutionPolicy Bypass -File installer\build.ps1
```

需要已安装的 .NET 8 SDK，以及 [Inno Setup 6](https://jrsoftware.org/isdl.php)。脚本会发布到 `dist\app`（依赖本机的 .NET 8 桌面运行时，不把运行时打进包里），再编出 `dist\TaskbarBattery-1.0.0-Setup.exe`。

只跑程序、不打安装包：

```powershell
dotnet publish -c Release -r win-x64 --self-contained false -o publish
```

然后运行 `publish\TaskbarBattery.exe`。`BatteryHub.exe` 和 `headsetcontrol.exe` 会一起复制到 `publish\native\`。

`publish` 和 `dist` 不提交。

## 许可

任务栏程序自己的界面和 Sora V3 读取在这个仓库里。

`native\BatteryHub.exe` 和 `native\headsetcontrol.exe` 是上游程序，GPL-3.0。许可全文在 `native\LICENSE.txt`，第三方声明在 `native\THIRD_PARTY_NOTICES.txt`。BatteryHub 的源码在 <https://github.com/krisgfx9/Wireless-Device-Battery-Monitor>，这里用的是 1.1.4。
