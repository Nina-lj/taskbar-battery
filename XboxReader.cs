using System.Runtime.InteropServices;
using Windows.Devices.Power;
using Windows.Gaming.Input;
using Windows.System.Power;

namespace TaskbarBattery;

static class XboxReader
{
    static bool _armed;

    public static void Arm()
    {
        if (_armed) return;
        _armed = true;
        RawGameController.RawGameControllerAdded += static (_, _) => { };
        Gamepad.GamepadAdded += static (_, _) => { };
    }

    public static List<DeviceView> Read()
    {
        Arm();
        var list = new List<DeviceView>();
        try
        {
            var pads = RawGameController.RawGameControllers;
            int index = 0;
            foreach (var raw in pads)
            {
                ushort vid = raw.HardwareVendorId;
                ushort pid = raw.HardwareProductId;
                if (vid != 0x045E || pid is 0x028E or 0x0719 or 0x02A1) continue;
                int? percent = null;
                bool charging = false;
                bool live = false;
                try
                {
                    BatteryReport? report = raw.TryGetBatteryReport();
                    if (report != null && report.Status != BatteryStatus.NotPresent)
                    {
                        int? full = report.FullChargeCapacityInMilliwattHours;
                        int? rem = report.RemainingCapacityInMilliwattHours;
                        if (full is > 0 && rem is int remaining)
                        {
                            percent = Math.Clamp(remaining * 100 / full.Value, 0, 100);
                            live = true;
                        }
                        charging = report.Status == BatteryStatus.Charging;
                    }
                }
                catch (Exception ex)
                {
                    Log.Write("xbox wgi: " + ex.Message);
                }
                string name = string.IsNullOrWhiteSpace(raw.DisplayName) ? "Xbox" : raw.DisplayName;
                list.Add(new DeviceView
                {
                    Key = $"xbox-{pid:X4}-{index}",
                    Name = ShortName(name),
                    Kind = "xbox",
                    Percent = percent,
                    Charging = charging,
                    Full = charging && percent >= 100,
                    Live = live,
                    Via = "Xbox",
                });
                index++;
            }
        }
        catch (Exception ex)
        {
            Log.Write("xbox enum: " + ex.Message);
        }

        if (list.Count > 0)
        {
            Note(list);
            return list;
        }
        var fallback = XInputFallback();
        Note(fallback);
        return fallback;
    }

    static void Note(List<DeviceView> list)
    {
        foreach (var device in list) Activity.See(device.Key);
        try
        {
            bool any = false;
            foreach (var pad in Gamepad.Gamepads)
            {
                var reading = pad.GetCurrentReading();
                if (reading.Buttons != GamepadButtons.None
                    || reading.LeftTrigger > 0.2f || reading.RightTrigger > 0.2f
                    || Math.Abs(reading.LeftThumbstickX) > 0.25f || Math.Abs(reading.LeftThumbstickY) > 0.25f
                    || Math.Abs(reading.RightThumbstickX) > 0.25f || Math.Abs(reading.RightThumbstickY) > 0.25f)
                    any = true;
            }
            if (any)
                foreach (var device in list) Activity.Touch(device.Key);
        }
        catch (Exception ex)
        {
            Log.Write("xbox input: " + ex.Message);
        }
    }

    static string ShortName(string name)
    {
        if (name.Contains("Xbox", StringComparison.OrdinalIgnoreCase)) return "Xbox";
        return name.Length > 16 ? "Xbox" : name;
    }

    static List<DeviceView> XInputFallback()
    {
        for (uint slot = 0; slot < 4; slot++)
        {
            if (Native.XInputGetState(slot, out _) != 0) continue;
            var battery = new XINPUT_BATTERY_INFORMATION();
            if (Native.XInputGetBatteryInformation(slot, 0, ref battery) != 0) continue;
            if (battery.BatteryType is 0x00 or 0x01 or 0xFF) continue;
            int percent = battery.BatteryLevel switch
            {
                0 => 10,
                1 => 40,
                2 => 70,
                _ => 100,
            };
            return [new DeviceView
            {
                Key = "xbox-xinput",
                Name = "Xbox",
                Kind = "xbox",
                Percent = percent,
                Charging = false,
                Live = true,
                Via = "XInput",
            }];
        }
        return [];
    }

    [StructLayout(LayoutKind.Sequential)]
    struct XINPUT_GAMEPAD
    {
        public ushort Buttons;
        public byte LeftTrigger, RightTrigger;
        public short ThumbLX, ThumbLY, ThumbRX, ThumbRY;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct XINPUT_STATE
    {
        public uint PacketNumber;
        public XINPUT_GAMEPAD Gamepad;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct XINPUT_BATTERY_INFORMATION
    {
        public byte BatteryType;
        public byte BatteryLevel;
    }

    static class Native
    {
        [DllImport("xinput1_4.dll")] public static extern uint XInputGetState(uint user, out XINPUT_STATE state);
        [DllImport("xinput1_4.dll")] public static extern uint XInputGetBatteryInformation(uint user, byte devType, ref XINPUT_BATTERY_INFORMATION battery);
    }
}
