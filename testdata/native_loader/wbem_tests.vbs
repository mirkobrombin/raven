' Management instrumentation as scripts use it, run by cscript: connections, queries, the members of a class by their own names, methods,
' paths, times, sinks and the names that begin with winmgmts. Each Check compares the text of a value with the text it should have; the
' script prints how many checks passed when all of them held.

Option Explicit
Dim failures, checks
failures = 0
checks = 0

Sub Check(actual, expected, label)
	checks = checks + 1
	If CStr(actual) <> CStr(expected) Then
		failures = failures + 1
		WScript.StdErr.WriteLine "FAIL " & label & ": got [" & actual & "], want [" & expected & "]"
	End If
End Sub

Sub CheckTrue(condition, label)
	Check CStr(CBool(condition)), CStr(True), label
End Sub

' A connection and what a query finds.
Dim locator, services, systems, system, count
Set locator = CreateObject("WbemScripting.SWbemLocator")
Set services = locator.ConnectServer(".", "root\cimv2")
Set systems = services.ExecQuery("SELECT * FROM Win32_OperatingSystem")
Check systems.Count, 1, "one operating system"
count = 0
For Each system In systems
	count = count + 1
	CheckTrue Len(system.Caption) > 0, "the caption of the system"
	Check system.Properties_("Caption").Value, system.Caption, "a property by its name and by the set"
	Check system.Properties_.Item("Caption").Name, "Caption", "the name of a property"
	Check system.Properties_("Caption").CIMType, 8, "the type of a property"
	Check system.Path_.Class, "Win32_OperatingSystem", "the class of a path"
	Check system.SystemProperties_("__CLASS").Value, "Win32_OperatingSystem", "a property of the system"
Next
Check count, 1, "a walk over the list"
Check systems.ItemIndex(0).Path_.Class, "Win32_OperatingSystem", "an object by its place"

' Failures have a number and a description.
Dim missing, number, text
On Error Resume Next
Set missing = services.Get("Win32_NoSuchClass")
number = Err.Number
text = Err.Description
Err.Clear
Set missing = system.NoSuchProperty
CheckTrue Err.Number <> 0, "an unknown member"
Err.Clear
On Error GoTo 0
Check Hex(number), "80041002", "the number of a class there is none of"
Check Trim(text), "Not found", "the description of a class there is none of"

' The names that begin with winmgmts.
Dim named, again
Set named = GetObject("winmgmts:")
Check named.ExecQuery("SELECT * FROM Win32_OperatingSystem").Count, 1, "the default namespace"
Set again = GetObject("winmgmts:{impersonationLevel=impersonate,authenticationLevel=pkt,(Debug,!Shutdown)}!\\.\root\cimv2")
Check again.Security_.ImpersonationLevel, 3, "a level told in a name"
Check again.Security_.AuthenticationLevel, 4, "another level told in a name"
Check again.Security_.Privileges.Count, 2, "privileges told in a name"
Check again.Security_.Privileges(20 - 1).Name, "SeDebugPrivilege", "a privilege by its number"
Check again.Security_.Privileges(18).IsEnabled, False, "a privilege turned off"
Dim process
Set process = GetObject("winmgmts:\\.\root\cimv2:Win32_Process")
Check process.Path_.IsClass, True, "a class by a name"
Check process.Path_.RelPath, "Win32_Process", "its path"

' Classes tell their members.
Dim member, creates
creates = False
For Each member In process.Methods_
	If member.Name = "Create" Then creates = True
Next
CheckTrue creates, "the methods of a class"
CheckTrue process.Methods_("Create").InParameters.Properties_.Count >= 1, "what a method takes"

' A method called by its name gives through its arguments, and one called by the connection through an object.
Dim id, result, command
command = "cmd.exe /c ping -n 30 127.0.0.1"
result = process.Create(command, Null, Null, id)
Check result, 0, "a process made by a method"
CheckTrue id > 0, "its number, from an argument"
Dim found, one
Set found = services.ExecQuery("SELECT * FROM Win32_Process WHERE ProcessId = " & id)
Check found.Count, 1, "the process it made"
For Each one In found
	Check one.Terminate(), 0, "its end"
Next
Dim parameters, answer
Set parameters = process.Methods_("Create").InParameters.SpawnInstance_()
parameters.CommandLine = "cmd.exe /c exit 0"
Set answer = services.ExecMethod("Win32_Process", "Create", parameters)
Check answer.ReturnValue, 0, "a method called by the connection"
CheckTrue answer.ProcessId > 0, "what it gives"
