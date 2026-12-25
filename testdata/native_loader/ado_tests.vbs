' ActiveX Data Objects from a script, on the table of people that the driver beside this file keeps. The program that installs the driver runs
' it with cscript. Each Check compares the text of a value with the text it should have.

Option Explicit
Dim failures, checks
failures = 0
checks = 0

Sub Check(actual, expected, label)
	Dim got
	checks = checks + 1
	On Error Resume Next
	got = CStr(actual)
	If Err.Number <> 0 Then got = "error " & Err.Number & " " & Err.Description
	On Error GoTo 0
	If got <> CStr(expected) Then
		failures = failures + 1
		WScript.StdErr.WriteLine "FAIL " & label & ": got [" & got & "], want [" & expected & "]"
	End If
End Sub

Const Source = "Driver={Raven Test People};UID=me"
Dim base, rows, field, text, command, stream, other, before, affected, number

' Connections, and what goes wrong with them.
Set base = CreateObject("ADODB.Connection")
Check base.State, 0, "state of a closed connection"
On Error Resume Next
base.Open Source & ";PWD=wrong"
number = Err.Number
text = Err.Description
Check number <> 0, True, "a wrong password fails"
Check InStr(text, "who are you") > 0, True, "the driver's words"
Check base.Errors.Count, 1, "one error"
Check base.Errors(0).SQLState, "28000", "state of the error"
Check base.Errors(0).NativeError, 77, "number of the error"
Err.Clear
On Error GoTo 0
base.Open Source
Check base.State, 1, "state of an open connection"
Check base.Properties("DBMS Name"), "People", "a property of the database"
Check base.DefaultDatabase, "village", "DefaultDatabase"

' Reading, one row after the other.
text = ""
Set rows = base.Execute("SELECT * FROM people")
Check rows.Fields.Count, 5, "columns"
For Each field In rows.Fields
	text = text & field.Name & ":" & field.Type & ";"
Next
Check text, "id:3;name:202;worth:131;born:135;note:203;", "names and types"
Check rows("name"), "Ann", "a field by its name"
Check rows(0) + 1, 2, "a field by its place"
Check rows.Fields.Item("name"), "Ann", "a field by its name"
Check rows("worth") * 2, 21, "an exact number"
Check Year(rows("born").Value) & "-" & Hour(rows("born").Value), "1990-3", "a moment"
Check Len(rows("note")), 300, "a long text"
Check Right(rows("note"), 4), "klmn", "the end of the long text"
Check rows("name").DefinedSize & " " & rows("name").ActualSize, "30 6", "sizes"
rows.MoveNext
Check rows("name"), "Bob", "the second row"
Check IsNull(rows("worth").Value), True, "a value that is not there"
rows.MoveNext
Check rows("name"), "Zo" & ChrW(235), "a letter beyond ASCII"
rows.MoveNext
Check rows.EOF, True, "the end"
rows.Close

' Rows that stay in memory: moving, sorting, filtering, finding.
Set rows = CreateObject("ADODB.Recordset")
rows.CursorLocation = 3
rows.Open "SELECT * FROM people", base, 3, 3
Check rows.RecordCount, 3, "RecordCount"
rows.MoveLast
Check rows.AbsolutePosition & rows("id"), "33", "the last row"
rows.MovePrevious
Check rows("id"), 2, "one back"
before = rows.Bookmark
rows.MoveFirst
rows.Bookmark = before
Check rows("id"), 2, "back to the bookmark"
rows.Sort = "name DESC"
rows.MoveFirst
Check rows("id"), 3, "sorted backwards"
rows.Sort = ""
rows.Filter = "id > 1 AND name LIKE 'B*'"
Check rows.RecordCount & rows("name"), "1Bob", "filtered"
rows.Filter = 0
rows.MoveFirst
rows.Find "name = 'Bob'"
Check rows("id"), 2, "found"
rows.MoveFirst
Check UBound(rows.GetRows(2, , "name"), 2), 1, "GetRows"
rows.MoveFirst
text = rows.GetString(2, 1, ",", ";", "none")
Check Left(text, 11) & Right(text, 3), "1,Ann,10.5,mn;", "GetString"
rows.MoveFirst
