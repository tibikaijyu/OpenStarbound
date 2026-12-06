if (-not ('OpenStarboundBenchmarkAffinity' -as [type])) {
  Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

public static class OpenStarboundBenchmarkAffinity {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct StartupInfo {
        public uint Size;
        public string Reserved, Desktop, Title;
        public uint X, Y, XSize, YSize, XCountChars, YCountChars, FillAttribute, Flags;
        public ushort ShowWindow, ReservedCount;
        public IntPtr ReservedPointer, StandardInput, StandardOutput, StandardError;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ProcessInfo {
        public IntPtr Process, Thread;
        public uint ProcessId, ThreadId;
    }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CreateProcess(string application, StringBuilder command, IntPtr processAttrs,
        IntPtr threadAttrs, bool inheritHandles, uint creationFlags, IntPtr environment, string directory,
        ref StartupInfo startup, out ProcessInfo created);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetProcessAffinityMask(IntPtr process, UIntPtr mask);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetProcessAffinityMask(IntPtr process, out UIntPtr mask, out UIntPtr systemMask);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern uint ResumeThread(IntPtr thread);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool TerminateProcess(IntPtr process, uint exitCode);

    [DllImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CloseHandle(IntPtr value);

    public static string ReadMask(Process process) {
        return ReadMask(process.Handle).ToUInt64().ToString("X");
    }

    private static UIntPtr ReadMask(IntPtr process) {
        if (!GetProcessAffinityMask(process, out var mask, out _))
            throw new Win32Exception();
        return mask;
    }

    public static Process Start(string executable, string bootConfig, string directory, string maskHex) {
        var mask = new UIntPtr(Convert.ToUInt64(maskHex, 16));
        const uint StartfUseShowWindow = 1, CreateSuspended = 4;
        var startup = new StartupInfo { Size = (uint)Marshal.SizeOf<StartupInfo>(), Flags = StartfUseShowWindow };
        var cmd = new StringBuilder("\"" + executable + "\" -bootconfig \"" + bootConfig + "\"");
        if (!CreateProcess(executable, cmd, IntPtr.Zero, IntPtr.Zero, false, CreateSuspended, IntPtr.Zero,
                           directory, ref startup, out var created))
            throw new Win32Exception();
        try {
            if (!SetProcessAffinityMask(created.Process, mask))
                throw new Win32Exception();
            if (ReadMask(created.Process) != mask)
                throw new InvalidOperationException("New process did not retain the requested affinity mask.");
            var process = Process.GetProcessById((int)created.ProcessId);
            if (ResumeThread(created.Thread) == uint.MaxValue)
                throw new Win32Exception();
            return process;
        } catch {
            TerminateProcess(created.Process, 1);
            throw;
        } finally {
            CloseHandle(created.Thread);
            CloseHandle(created.Process);
        }
    }
}
'@
}
