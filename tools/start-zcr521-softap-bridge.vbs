Option Explicit

Dim shell, fso, pwsh, launcher, command, exitCode, name
Dim userEnv, processEnv
Set shell = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")

' Prefer stable installation aliases, not a disposable agent cache.
pwsh = shell.ExpandEnvironmentStrings("%ProgramFiles%\PowerShell\7\pwsh.exe")
If Not fso.FileExists(pwsh) Then
    pwsh = shell.ExpandEnvironmentStrings("%LOCALAPPDATA%\Microsoft\WindowsApps\pwsh.exe")
End If
If Not fso.FileExists(pwsh) Then
    WScript.Quit 2
End If

' Refresh connection settings even if Task Scheduler inherited stale values.
Set userEnv = shell.Environment("USER")
Set processEnv = shell.Environment("PROCESS")
For Each name In Array("ZCR521_TRANSPORT", "ZCR521_LAN_HOST", "ZCR521_LAN_HOSTS", "ZCR521_LAN_SOURCE", "ZCR521_BRIDGE_HOST", "ZCR521_BRIDGE_PORT", "ZCR521_PHONE_PORT", "ZCR521_USB_FALLBACK_ENABLED")
    processEnv(name) = userEnv(name)
Next

shell.CurrentDirectory = fso.GetParentFolderName(WScript.ScriptFullName)
launcher = fso.BuildPath(shell.CurrentDirectory, "start-zcr521-softap-bridge.ps1")
command = Chr(34) & pwsh & Chr(34) & " -NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -File " & Chr(34) & launcher & Chr(34)

' Keep the task Running; return child failures to Task Scheduler recovery.
exitCode = shell.Run(command, 0, True)
WScript.Quit exitCode
