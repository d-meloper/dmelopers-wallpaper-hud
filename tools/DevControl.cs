using System;
using System.Runtime.InteropServices;
using System.Text;

public static class HudDevControlV2 {
    public const uint ProtocolQuery=0x8020, ReadyQuery=0x8021, Shutdown=0x802e;
    public const long LegacyProtocol=0x44485631, Protocol=0x44485632;
    delegate bool EnumProc(IntPtr window,IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc callback,IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window,out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr window,StringBuilder text,int count);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr window,uint message,IntPtr wp,IntPtr lp);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern IntPtr SendMessageTimeout(IntPtr window,uint message,IntPtr wp,IntPtr lp,uint flags,uint timeout,out IntPtr result);
    public static IntPtr Controls(int processId) {
        IntPtr result=IntPtr.Zero;
        EnumWindows(delegate(IntPtr window,IntPtr unused) {
            uint pid; GetWindowThreadProcessId(window,out pid);
            if (pid==processId) {
                var name=new StringBuilder(128); GetClassName(window,name,name.Capacity);
                if (name.ToString()=="DMeloper.WallpaperHUD.ImageProbe.Controls") result=window;
            }
            return true;
        },IntPtr.Zero);
        return result;
    }
    static long Query(IntPtr window,uint message,IntPtr wp) {
        IntPtr result;
        return SendMessageTimeout(window,message,wp,IntPtr.Zero,2,1000,out result)==IntPtr.Zero?-2:result.ToInt64();
    }
    public static bool Ready(IntPtr window) {
        if (window==IntPtr.Zero) return false;
        var protocol=Query(window,ProtocolQuery,IntPtr.Zero);
        return (protocol==Protocol || protocol==LegacyProtocol) && Query(window,ReadyQuery,IntPtr.Zero)==1;
    }
    public static bool RequestShutdown(IntPtr window) {
        if (window==IntPtr.Zero || !IsWindowEnabled(window)) return false;
        var protocol=Query(window,ProtocolQuery,IntPtr.Zero);
        if (protocol==Protocol) return PostMessage(window,Shutdown,IntPtr.Zero,IntPtr.Zero);
        // The old controller used WM_CLOSE as its orderly process-exit request.
        return protocol==LegacyProtocol && PostMessage(window,0x0010,IntPtr.Zero,IntPtr.Zero);
    }
}
