namespace Yigan;

/// <summary>版本号常量。联机上报一律用 APK 版号，EXE 自己的构建号只用于界面与诊断�?/summary>
public static class Program
{
    /// <summary>APK 版本号：联机握手/版本校验都用它，必须与上�?web/game.js �?APP_VERSION 一致�?/summary>
    public const string AppVersion = "2.15.13";

    /// <summary>EXE 完整版本号：{APK 版本}.{EXE 修改次数}，用于窗口标题、关于页与安装包文件名�?/summary>
    public const string ExeVersion = "2.15.13.1";

    /// <summary>联机协议版本，必须与 APK 保持一致�?/summary>
    // 联机协议版本：必须与 web/game.js 的 LAN_NET_VERSION 完全一致。
    // 上游从 1.4.51 起把它改成了版本号本身（不再是 yigan-lan-N），
    // 不一致会被主机以「联机协议不兼容」直接拒绝，所以这里跟 AppVersion 同步。
    // 联机协议版本独立于 AppVersion：上游从 1.5.1 起就是这样，
    // 改 AppVersion 时不要连带改它，否则跨端联机会被拒。
    public const string NetVersion = "1.5.11";   // 必须与 web/game.js 的 LAN_NET_VERSION 一致
}
