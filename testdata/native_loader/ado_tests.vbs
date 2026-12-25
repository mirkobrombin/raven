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

' Changes, which go back as statements.
rows.AddNew
rows("name") = "Dan"
rows("worth") = 7.25
rows.Update
Check rows("id"), 4, "the number of the new row"
rows("name") = "Daniel"
rows("worth") = Null
rows.Update
Check base.Execute("SELECT * FROM people WHERE ""id"" = 4")("name"), "Daniel", "changed in the database"
rows.Delete
Check rows.RecordCount, 3, "gone"
Check base.Execute("SELECT * FROM people WHERE ""id"" = 4").EOF, True, "gone from the database"
On Error Resume Next
text = CStr(base.Execute("SELECT * FROM people WHERE ""id"" = 4")("name"))
number = Err.Number
text = Err.Description
On Error GoTo 0
Check number & " " & (InStr(text, "BOF") > 0), "3021 True", "the value of a row that is not there"
rows.MoveFirst
rows("name") = "Anna"
Check rows("name").OriginalValue & " " & rows.EditMode, "Ann 1", "while it changes"
rows.CancelUpdate
Check rows("name"), "Ann", "as before"

' Someone else changed the row meanwhile.
base.Execute "UPDATE ""people"" SET ""worth"" IS NULL WHERE ""id"" IS NULL", affected
Check affected, 0, "nobody without a number"
rows.Close

' Transactions.
base.BeginTrans
rows.Open "SELECT * FROM people", base, 3, 3
rows("name") = "Nobody"
rows.Update
base.RollbackTrans
rows.Close
Check base.Execute("SELECT * FROM people")("name"), "Ann", "rolled back"

' Many changes at once, without the connection.
rows.CursorLocation = 3
rows.Open "SELECT * FROM people", base, 3, 4
Set rows.ActiveConnection = Nothing
rows("name") = "Amy"
rows.MoveNext
rows("name") = "Ben"
rows.Update
Check base.Execute("SELECT * FROM people")("name"), "Ann", "not yet"
Set rows.ActiveConnection = base
rows.UpdateBatch
Check base.Execute("SELECT * FROM people WHERE ""id"" = 2")("name"), "Ben", "all at once"
rows.Close

' Commands with parameters.
Set command = CreateObject("ADODB.Command")
Set command.ActiveConnection = base
command.CommandText = "SELECT * FROM people WHERE ""id"" = ?"
command.Parameters.Append command.CreateParameter("who", 3, 1, , 3)
Check command.Execute()("name"), "Zo" & ChrW(235), "a parameter"
command("who") = 1
Check command.Execute()("name"), "Amy", "another value"
Check command.Execute(, Array(2))("name"), "Ben", "a value for this time"
Set command = CreateObject("ADODB.Command")
Set command.ActiveConnection = base
command.CommandText = "double"
command.CommandType = 4
command.Parameters.Append command.CreateParameter("one", 3, 1, , 21)
command.Parameters.Append command.CreateParameter("twice", 3, 2)
command.Execute
Check command("twice"), 42, "what the procedure gives back"

' More than one result.
Set rows = base.Execute("SELECT * FROM people WHERE ""id"" = 3; SELECT * FROM people WHERE ""id"" = 2")
Check rows("id"), 3, "the first result"
Set rows = rows.NextRecordset
Check rows("id"), 2, "the second result"

' What is in the database.
Set rows = base.OpenSchema(20)
Check rows("TABLE_NAME") & " " & rows("TABLE_TYPE"), "people TABLE", "its tables"
Set rows = base.OpenSchema(4)
text = ""
Do Until rows.EOF
	text = text & rows("COLUMN_NAME") & " "
	rows.MoveNext
Loop
Check text, "id name worth born note ", "its columns"

' Rows that never saw a database, kept as XML and read again.
Set rows = CreateObject("ADODB.Recordset")
rows.Fields.Append "city", 202, 40
rows.Fields.Append "people", 3, , 32
rows.Open
rows.AddNew Array("city", "people"), Array("Rome", 2800000)
rows.AddNew
rows("city") = "M<&>""x"
rows.Update
Set stream = CreateObject("ADODB.Stream")
rows.Save stream, 1
stream.Position = 0
Set other = CreateObject("ADODB.Recordset")
other.Open stream
Check other.RecordCount & other("city") & other("people"), "2Rome2800000", "read again"
other.MoveNext
Check other("city"), "M<&>""x", "letters XML writes otherwise"
Check IsNull(other("people").Value), True, "still not there"

' Streams.
Set stream = CreateObject("ADODB.Stream")
stream.Type = 2
stream.Charset = "utf-8"
stream.Open
stream.WriteText "one" & ChrW(233), 1
stream.WriteText "two"
stream.Position = 0
Check stream.ReadText(-2), "one" & ChrW(233), "a line"
Check stream.ReadText(-1), "two", "the rest"
Check stream.Size, 13, "its bytes, with the mark"
Set other = CreateObject("ADODB.Stream")
other.Open
stream.Position = 0
stream.CopyTo other
other.Position = 0
Check Len(other.ReadText), 9, "a copy of all of it"
other.Close
stream.Position = 0
stream.Type = 1
Check LenB(stream.Read(3)), 3, "bytes"
stream.Close

base.Close
Check base.State, 0, "closed again"

If failures = 0 Then
	WScript.Echo checks & " checks passed"
	WScript.Quit 7
End If
WScript.Echo failures & " of " & checks & " checks failed"
WScript.Quit 1
