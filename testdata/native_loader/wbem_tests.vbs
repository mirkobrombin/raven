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

' The registry through its provider, whose lists are arrays.
Dim registry, keys, kinds, value
Set registry = GetObject("winmgmts:\\.\root\default:StdRegProv")
Check registry.EnumKey(&H80000002, "SOFTWARE\Microsoft", keys), 0, "keys listed"
CheckTrue IsArray(keys), "the list of keys"
CheckTrue UBound(keys) > 0, "keys in the list"
Check registry.CreateKey(&H80000001, "Software\RavenWbem"), 0, "a key made"
Check registry.SetStringValue(&H80000001, "Software\RavenWbem", "text", "kept"), 0, "a value set"
Check registry.GetStringValue(&H80000001, "Software\RavenWbem", "text", value), 0, "a value read"
Check value, "kept", "the value"
Check registry.SetBinaryValue(&H80000001, "Software\RavenWbem", "bytes", Array(1, 2, 250)), 0, "bytes set"
Check registry.GetBinaryValue(&H80000001, "Software\RavenWbem", "bytes", value), 0, "bytes read"
Check UBound(value) & " " & value(2), "2 250", "the bytes"
Check registry.DeleteKey(&H80000001, "Software\RavenWbem"), 0, "the key gone"

' Paths in parts.
Dim path
Set path = CreateObject("WbemScripting.SWbemObjectPath")
path.Path = "\\server\root\cimv2:Win32_LogicalDisk.DeviceID=""C:"""
Check path.Server, "server", "the server of a path"
Check path.Namespace, "root\cimv2", "its namespace"
Check path.ParentNamespace, "root", "the one above"
Check path.Class, "Win32_LogicalDisk", "its class"
Check path.Keys.Count, 1, "its keys"
Check path.Keys("DeviceID").Value, "C:", "a key"
Check path.IsClass, False, "a path of an instance"
path.SetAsClass
Check path.RelPath, "Win32_LogicalDisk", "a path made one of a class"

' Times in parts.
Dim moment
Set moment = CreateObject("WbemScripting.SWbemDateTime")
moment.Value = "20240229123456.500000+060"
Check moment.Year & " " & moment.Month & " " & moment.Day & " " & moment.Hours & " " & moment.Minutes & " " & moment.Seconds, "2024 2 29 12 34 56", "a time in parts"
Check moment.Microseconds & " " & moment.UTC, "500000 60", "the rest of it"
Check moment.GetFileTime(False), "133536800965000000", "a time of files"
Check Year(moment.GetVarDate(False)) & " " & Hour(moment.GetVarDate(False)), "2024 11", "a time of scripts"
moment.SetVarDate DateSerial(2020, 1, 2) + TimeSerial(3, 4, 5), False
Check moment.Value, "20200102030405.000000+000", "a time from a script"
moment.Value = "00000001020304.000000:000"
Check moment.IsInterval & " " & moment.Day & " " & moment.Hours, "True 1 2", "a span"

' Values that go along with calls.
Dim values
Set values = CreateObject("WbemScripting.SWbemNamedValueSet")
values.Add "first", 1
values.Add "second", "two"
Check TypeName(values) & " " & TypeName(values("first")), "SWbemNamedValueSet SWbemNamedValue", "the types of the objects"
Check values.Count & " " & values("second").Value, "2 two", "named values"
values.Remove "first"
Check values.Count, 1, "one fewer"

' Objects read anew.
Dim refresher, item
Set refresher = CreateObject("WbemScripting.SWbemRefresher")
Set item = refresher.AddEnum(services, "Win32_OperatingSystem")
refresher.Refresh
Check item.IsSet & " " & item.ObjectSet.Count & " " & refresher.Count, "True 1 1", "a list read anew"

' Calls whose answers a sink hears, and events that keep coming until it is cancelled.
Dim sink, ready, ended, status, waited
ready = 0
ended = 0
Set sink = WScript.CreateObject("WbemScripting.SWbemSink", "Sink_")
Sub Sink_OnObjectReady(object, context)
	ready = ready + 1
	If object.Path_.Class = "Win32_OperatingSystem" Then text = object.Caption
End Sub
Sub Sink_OnCompleted(code, failure, context)
	ended = ended + 1
	status = code
End Sub
Sub WaitFor(objects, ends)
	waited = 0
	Do While (ready < objects Or ended < ends) And waited < 200
		WScript.Sleep 50
		waited = waited + 1
	Loop
End Sub
text = ""
services.ExecQueryAsync sink, "SELECT * FROM Win32_OperatingSystem"
WaitFor 1, 1
Check ready & " " & ended & " " & status, "1 1 0", "the answers of a query"
CheckTrue Len(text) > 0, "the object a sink heard of"
ready = 0
ended = 0
services.ExecNotificationQueryAsync sink, "SELECT * FROM __InstanceCreationEvent WITHIN 1 WHERE TargetInstance ISA 'Win32_Process'"
Check process.Create(command, Null, Null, id), 0, "a process to hear of"
WaitFor 1, 0
CheckTrue ready > 0, "the event of a new process"
sink.Cancel
WaitFor 0, 1
Check ended & " " & Hex(status), "1 80041032", "a call cancelled"
For Each one In services.ExecQuery("SELECT * FROM Win32_Process WHERE ProcessId = " & id)
	one.Terminate
Next
WScript.DisconnectObject sink

If failures = 0 Then WScript.Echo checks & " checks passed" Else WScript.Quit 1
