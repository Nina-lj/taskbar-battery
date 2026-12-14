# 任务栏电量

Windows 任务栏上的电量条。贴在通知区左边，每个设备一个图标加百分比。充电时数字旁是闪电，充满后是对勾。低电量（20% 及以下）数字变红。睡着的设备变淡，保留上一次读数。

左键点某个设备弹出电量面板（Win11 亚克力，跟随系统深浅色），展开这个设备的电量曲线；再点同一个设备收起，点别的设备切换。右键是菜单。滚轮改主音量。可以把条子拖到任务栏上别的位置。

## 能读哪些设备

鼠标、键盘、耳机、手柄。连接方式不限：蓝牙、2.4 GHz 接收器、有线。

电量协议写在这个仓库的 C++ 里（`src`），不运行别人的程序。报告格式参照 [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor) 的 `src/drivers`。

已经接上的：

- 罗技 HID++（Unifying、Bolt、Lightspeed、蓝牙）、雷蛇、赛睿、海盗船、HyperX、Glorious，以及 HID 电量用法页
- 索尼 DualSense、Xbox 手柄（Windows.Gaming.Input）
- Ninjutso Sora V3、Sora V2、Ten / Ten Air
- 苹果 AirPods / Beats（蓝牙广播，10% 一档）
- 三星 Galaxy Buds（RFCOMM，连上后耳机自己推状态，程序不写数据）
- JBL Quantum（HIDV1 / HIDV3）、8BitDo、GameSir、飞智、酷冷 MM712 / MM731、Switch Pro（只听完整输入报告）
- Compx 17 字节报告（Kysona、Pulsar、ATK / VXE、G-Wolves、Hitscan、Redragon、HECATE 鼠标）、ATK BitMouse / Holtek、LAMZU、迈从 G3 / V9 Pro、雷柏式 Raigor、Semico 键盘、机械师 L7、ICARUS、ENDORFY、Darmoshark、西伯利亚、AULA SC580、Zebronics、ZOWIE、Akko
- 鼠标键盘接收器：Keychron、Cherry / Xtrfy、Wobkey、NuPhy Halo、ATK 键盘、RK、雷柏、Finalmouse、RAWM、VAXEE、WLMouse、Scyrox、Endgame Gear、DAREU、EWEADN、AJAZZ、SONiX、AULA F99、FNATIC BOLT、迈从键盘、VGN、荣元（只读电量）、Fantech、Glorious Model I 2
- 耳机和音箱：ROG、Jabra、雷蛇耳机、罗技 G435 / G735、Astro、Audeze、Turtle Beach、AKG、NZXT、缤特力、索尼 INZONE / Pulse 3D / 头戴（MDR）、Nothing、Soundcore、Moondrop、Alienware、Maono、赛睿 Nova Elite、冰豹、北通、Sapjoy、Moto Buds、Marshall EMBERTON II、JBL Flip 7、雷神 ML903
- 手柄：GameSir Cyclone Pro（2.4 GHz 接收器在，电量走蓝牙 LE）、Armor X Pro（接收器插上后读 BLE 电量）、Steam Controller、PlayStation Link
- Fast Pair 广播（左耳、右耳、盒子，Jabra / Pixel Buds 这类）
- Windows 已经记下电量的已配对蓝牙设备

设备自己不上报电量时，这里也没有数。2.4 GHz 接收器按对应的 HID 协议读，不靠蓝牙缓存。

**AirPods / Beats。** 配对后听厂商广播，精度 10%。任务栏显示两只耳机里较低的那一只。右键菜单和托盘提示写左耳、右耳、盒子。1% 要另外装 `NTPodsAAP`、`PodPilotAap` 或 `MagicAAP`，这个仓库不带内核驱动。

**Ninjutso Sora V3。** 接收器 `093A:EB02`，有线 `093A:E010`。feature report `0x06`，电量命令 `0x12`，充电命令 `0x11`，数值在第 8 字节。

手柄要按一下 PS / Xbox 键，游戏手柄接口才会出现，否则读不到。

## 界面

电量面板：每个设备一行，图标、名称、连接方式和状态（充电中、已充满、休眠中、电量低、未连接）、电池图形和百分比。点一行展开电量曲线，时间轴按已有记录在 6 / 12 / 24 / 48 小时之间自动缩放，超过 3 小时没记录的空档画成虚线。底部是「立即刷新」和「设置」。Esc 或点面板外面关闭。

右键菜单（深浅色跟随系统）：

- 外观：图标 + 百分比、图标 + 电池 + 百分比、环形进度、上下排列；百分号、手柄品牌色、休眠变淡、底板、显示已断开的设备
- 刷新频率
- 通过蓝牙读取 DualSense 电量
- 静音快捷键：麦克风 Ctrl+Alt+Shift+M，扬声器 Ctrl+Alt+Shift+D
- 记录 / 清除电量历史
- 移回通知区旁边、开机自动启动

设置在 `%LOCALAPPDATA%\TaskbarBattery\config.json`。电量历史是同目录的 `battery_history.tsv`。开机启动是 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\TaskbarBattery`。

## 系统

64 位 Windows 10 2004（10.0.19041）或更新，包括 Windows 10 22H2 和 Windows 11。不支持 32 位，不支持 Windows 10 1909 及更早。

原生 Win32 程序，不依赖 .NET。按当前用户安装，不需要管理员。

## 安装

安装包不放在仓库里。构建之后得到 `dist\TaskbarBattery-1.0.0-Setup.exe`。

向导可以选择目录，默认 `%LOCALAPPDATA%\Programs\TaskbarBattery`。开始菜单有「任务栏电量」。桌面快捷方式默认勾选。装完启动，并写入当前用户的开机启动。卸载删掉开机启动项。`%LOCALAPPDATA%\TaskbarBattery` 里的设置和历史留着。

## 构建

```powershell
powershell -ExecutionPolicy Bypass -File installer\build.ps1
```

需要 MinGW-w64 g++（UCRT）和 [Inno Setup 6](https://jrsoftware.org/isdl.php)。脚本编出 `dist\stage\TaskbarBattery.exe`（`-static`，不带 MinGW 的 DLL），再打成 `dist\TaskbarBattery-1.0.0-Setup.exe`。

只编译、不打安装包：`build.bat`，然后运行 `dist\stage\TaskbarBattery.exe`。

`publish` 和 `dist` 不提交。

## 许可

界面和设备读取都在这个仓库里。协议格式参照 BatteryHub 的驱动源码，源码在 <https://github.com/krisgfx9/Wireless-Device-Battery-Monitor>，GPL-3.0。
