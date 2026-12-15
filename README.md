# 任务栏电量

贴在通知区左边的电量条。每个设备一个图标加百分比。充电时数字旁是闪电，充满后是对勾。低电量数字变红。睡着的设备变淡，保留上一次读数。

## 功能

左键打开电量面板，点一行展开电量曲线，再点收起。右键一台设备可改名称、图标和这台的低电量阈值。右键条子是菜单。滚轮改主音量。条子可以拖动。

- 外观：图标 + 百分比、图标 + 电池 + 百分比、环形进度、上下排列；百分号、手柄品牌色、休眠变淡、底板、显示已断开的设备
- 刷新频率：15 / 30 / 60 秒
- 低电量提醒：10 / 15 / 20 / 30，默认 20。未充电且落到阈值及以下时托盘气泡报一次，电量回到阈值以上后再次跌破会再报。可选充满时提醒
- 通过蓝牙读取 DualSense 电量
- 静音快捷键：麦克风 Ctrl+Alt+Shift+M，扬声器 Ctrl+Alt+Shift+D
- 记录 / 清除电量历史
- 移回通知区旁边、开机自动启动
- 当前版本。检查更新，确认后下载安装包

设置在 `%LOCALAPPDATA%\TaskbarBattery\config.json`，电量历史是同目录的 `battery_history.tsv`。

## 支持的设备

**罗技。** Unifying、Bolt、LIGHTSPEED、蓝牙键鼠。G435、G735、G321、G PRO X 2、G522、ASTRO A20 X、A50 Gen 3 / 4 / 5、A50 X、A20。

**雷蛇。** 键鼠，含 Basilisk Ultimate。BlackShark V2 HyperSpeed、V2 Pro、V3、V3 Pro、V3 X、Barracuda X、Barracuda Pro、Kraken V3 Pro、Nari。

**赛睿。** Aerox、Prime、Rival 3、Rival 650。Arctis 1、7、7+、9、Pro、Nova 3P、Nova 5、Nova 7、Nova Pro、Nova Pro Omni、Nova Elite。

**海盗船。** 无线键鼠和耳机，含 Sabre v2 PRO、Sabre V2 Pro Ultralight。

**HyperX。** Cloud II、Cloud II Core、Cloud III、Cloud III S、Cloud Alpha、Cloud Stinger 3。Pulsefire Haste、Haste 2、Haste 2 Core、Haste 2 Mini、Saga Pro。

**华硕 ROG。** Azoth、Azoth 96 HE、Azoth Extreme、Azoth X、Falchion、Falchion RX、Strix Scope II 96、Strix Scope RX。Chakram、Chakram X、Gladius II / III、Harpe Ace、Harpe II、Keris、Keris II、Pugio II、Spatha X、Strix Carry、Strix Impact II / III、Omni 接收器。Delta II、Pelta、Cetra Open。TUF Gaming M4、TUF Mini。

**小米。** 游戏鼠标 2、无线鼠标 4 Pro。

**狼蛛。** G9、A7 Pro、G7、G7 Pro、G7 Max、G7L、F99 MAX、SC580。

**安达尔。** A980 Pro、EK75 Pro、A950 Wing、EM901X。Sharkoon Skiller SGM50W。

**Keychron。** K5 Max、K8 Max、Q6 Ultra 8K、Link 键盘。M1、M2、M3、M4、M5、M6、M7、G6 HE 8K、BM25、Nape Pro。

**ATK / VXE。** Zero、8K Nano、N9、N9 Pro、N9 Ultra、N9 V2、Mercury I / M1、V1、Z87、V75X、V100、Dragonfly R1、V87。

**VGN。** Dragonfly 3、F1 V5、OMNISOUND、S99、V98 Pro、N75 PRO、VXE75。

**雷柏。** VT0、VT1、VT2、VT3、VT7、VT9 及其 Max / Pro / Air 版本。

**迈从。** A5 Pro、A5 Pro Max、A5 Ultra、G3 V2、K87 V3、Mix 87-III、V9 Pro、V9 Pro 2、V9 Turbo、V9 Turbo+、X9。

**AJAZZ。** AK820 Max Plus、AK992、AJ200、无线鼠标。

**Attack Shark。** R3、R11 Ultra、V3 Pro、V6、X3 Max、X6、X8、X11、X98。

**Glorious。** Model O、O-、D、D-、D 2、D 2 PRO、I 2、O 2、O 2 Mini。

**Pulsar。** X2 V3、X2 V3 eS、Feinmann FO1、ZYWOO The Chosen X。

**LAMZU。** Maya、Maya X、Atlantis、Inca、Orcus、Paro、Tachi、Thorn。

**Endgame Gear。** OP1w 4k、XM2w 4k、XM2we。

**Ninjutso。** Sora、Sora V2、Sora V3、Ten、Ten Air。

**Finalmouse。** UltralightX、Starlight X。

**WLMouse。** Beast X、Beast MAX、Beast G、Sword X、YING。

**ZOWIE。** EC-CW、U2、DW。

**其他鼠标。** Bloody R72、R73、R76、R77。Chimera V2。Darmoshark、WAIZOWL OGM。VAXEE、RAWM、Scyrox V12M、Sprime PM1。RK MG6 Pro、RK M3。Redragon、HECATE、Hitscan Hyperlight、G-Wolves、Kysona。CROCIRIS X7、Arbiter Studio Akitsu。MSI VERSA 300 ELITE、Clutch GM31、Clutch GM41。机械师 L7、L9 X1。Fantech Helios Go XD5、Raigor。EWEADN S9、X23 Pro。Delux M800 Pro、M900 Pro。Motospeed X6。Niceboy MW400。Solakaka SM809 Pro。DEXP GS Flare。DARKRIM SHADOW。Zenith Pro。IPI PIAO。Inphic IN10。iRocks M31R。Incott。HATOR Quasar 3。Xtrfy M4。酷冷 MM712、MM731。Zebronics。Sinowealth。

**其他键盘。** NuPhy WH80、Halo96 V2。Wobkey Rainy75。CHERRY MX 3.0S、MX-LP 2.1。Akko V9 Dash Pro、Dash V9 Ultra。FNATIC BOLT。Lofree Flow 2。MonsGeek。I-CHIP。Semico。SONiX。PMO Wave 75、Aurora 80、P75、PMO 80。

**耳机和音箱。** 索尼 INZONE、PULSE 3D、Gold、Platinum、WH、WF、PULSE Explore。JBL Quantum、Flip 7。Jabra。缤特力 / Poly。AKG N9 Hybrid。Audeze Maxwell、Maxwell 2。Turtle Beach Stealth 700 Gen 3。NZXT Lift Elite。冰豹 Syn Max Air、Kone Pro Air、Kone XP Air。Nothing、CMF Ear。Soundcore Liberty、Life、Space。Marshall EMBERTON II。MOONDROP GM01 Pro。Alienware AW920H。MAONO PD200W。华为 FreeBuds 6。QCY H3 Pro。雷神 ML903。Havit H2039BG。ENDORFY Viro、Celeris 1800。西伯利亚 K03S。Fractal Scape。Moto Buds。Fast Pair 耳机。

**苹果。** AirPods、Beats、Beats Pill。

**手柄。** DualSense、Xbox、Switch Pro、8BitDo Ultimate 2。GameSir Nova、Cyclone、G7 Pro 8K、N3S、T3XS、Tarantula、NovaPro。飞智 Vader 5 Pro、Apex 5、Apex 6。北通 KP20、KP40D、KP70。Armor X Pro。Steam Controller。MOJHON。Press Play ICARUS V2、Atlas。

蓝牙标准电量服务、Windows 已记录电量的蓝牙设备、Phone Link。

## 系统

64 位 Windows 10 2004（10.0.19041）及更新版本，含 Windows 10 22H2 和 Windows 11。
