Set shell = CreateObject("WScript.Shell")
Set filesystem = CreateObject("Scripting.FileSystemObject")
folder = filesystem.GetParentFolderName(WScript.ScriptFullName)
shell.CurrentDirectory = folder
shell.Run Chr(34) & folder & "\app\AIForMusic.exe" & Chr(34) & " --workspace " & Chr(34) & folder & Chr(34), 1, False
