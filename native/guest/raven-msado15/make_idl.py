#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Write the IDL of ADO's type library from the public C++ declarations in adoint_backcompat.h.

The headers tell neither the numbers scripts call the members by nor which arguments may be left out, so those stand below."""
import re
import sys

LIBRARY_ID = "2a75196c-d9eb-4129-b803-931327f72d5c"
INTERFACE = re.compile(r'MIDL_INTERFACE\s*\("([0-9a-fA-F-]+)"\)\s*(\w+)\s*:\s*public\s+(\w+)\s*\{(.*?)\n\s*\};', re.S)
METHOD = re.compile(r'virtual\s+HRESULT\s+(?:STDMETHODCALLTYPE|__stdcall)\s+(\w+)\s*\(\s*(.*?)\)\s*=\s*0;', re.S)
ENUM = re.compile(r'\benum\s+(\w+)\s*\{([^}]*)\}\s*(\w+)\s*;', re.S)
FAILURE = re.compile(r'MAKE_HRESULT\s*\(\s*SEVERITY_ERROR\s*,\s*FACILITY_CONTROL\s*,\s*(\w+)\s*\)')

# The interfaces of the library, which COM's own objects stand before.
CHOSEN = ("_Collection", "_DynaCollection", "_ADO", "Error", "Errors", "Command15", "Command25", "_Command", "Connection15", "_Connection", "_Record", "_Stream",
          "Recordset15", "Recordset20", "Recordset21", "_Recordset", "Field15", "Field20", "Field", "Fields15", "Fields20", "Fields", "_Parameter", "Parameters",
          "Property", "Properties")
CLASSES = (("Connection", 0x514, "_Connection", "ConnectionEvents"), ("Command", 0x507, "_Command", None), ("Recordset", 0x535, "_Recordset", "RecordsetEvents"),
           ("Parameter", 0x50b, "_Parameter", None), ("Record", 0x560, "_Record", None), ("Stream", 0x566, "_Stream", None))
EVENTS = {"ConnectionEvents": 0x400, "RecordsetEvents": 0x266}
EVENT_IDS = {"CommitTransComplete": 3, "RollbackTransComplete": 2}


def numbered(first, names):
    return {name: first + index for index, name in enumerate(names.split())}


RECORDSET = {
    **numbered(0x3e8, "AbsolutePosition ActiveConnection BOF Bookmark CacheSize CursorType EOF"), "Fields": 0,
    **numbered(0x3f0, "LockType MaxRecords RecordCount Source AddNew CancelUpdate Close Delete GetRows Move MoveNext MovePrevious MoveFirst MoveLast Open Requery "
                      "Resync Update EditMode"),
    "Status": 0x405, "Filter": 0x406, "Sort": 0x407, "Clone": 0x40a, "UpdateBatch": 0x40b, "Supports": 0x40c,
    **numbered(0x417, "AbsolutePage PageSize CancelBatch PageCount CursorLocation NextRecordset MarshalOptions State Cancel DataSource Save Find"),
    **numbered(0x425, "ActiveCommand GetString StayInSync DataMember CompareBookmarks Seek Index"), "Collect": -8, "_xResync": 0x60030022, "_xClone": 0x60030030}
FIELD = {"ActualSize": 0x455, "Attributes": 0x40c, "DefinedSize": 0x44f, "Name": 0x44c, "Type": 0x44e, "Value": 0, "Precision": 0x60030007,
         "NumericScale": 0x60030008, "AppendChunk": 0x453, "GetChunk": 0x454, "OriginalValue": 0x450, "UnderlyingValue": 0x451, "DataFormat": 0x6003000d,
         "Status": 0x45c}
CONNECTION = {"ConnectionString": 0, **numbered(2, "CommandTimeout ConnectionTimeout Version Close Execute BeginTrans CommitTrans RollbackTrans Open Errors "
                                                   "DefaultDatabase IsolationLevel Attributes CursorLocation Mode Provider State OpenSchema"), "Cancel": 0x15}
COMMAND = {"ActiveConnection": 0x60030000, "CommandText": 0x60030003, "CommandTimeout": 0x60030005, "Prepared": 0x60030007, "Execute": 0x60030009,
           "CreateParameter": 0x6003000a, "Parameters": 0, "CommandType": 0x6003000c, "Name": 0x6003000e, "State": 0x60030010, "Cancel": 0x60030011,
           "CommandStream": 0x60030012, "Dialect": 0x60030013, "NamedParameters": 0x60030014}
RECORD = {**numbered(1, "ActiveConnection State Source Mode ParentURL MoveRecord CopyRecord DeleteRecord Open Close RecordType GetChildren Cancel"), "Fields": 0}
IDS = {
    "_Collection": {"Count": 0x60020000, "_NewEnum": -4, "Refresh": 0x60020002}, "_DynaCollection": {"Append": 0x60030000, "Delete": 0x60030001},
    "_ADO": {"Properties": 0x1f4}, "Error": {"Description": 0, **numbered(0x60020000, "Number Source"), **numbered(0x60020003, "HelpFile HelpContext SQLState NativeError")},
    "Errors": {"Item": 0, "Clear": 0x60030001}, "Command15": COMMAND, "Command25": COMMAND, "_Command": COMMAND, "Connection15": CONNECTION,
    "_Connection": CONNECTION, "_Record": RECORD,
    "_Stream": numbered(1, "Size EOS Position Type LineSeparator State Mode Charset Read Open Close SkipLine Write SetEOS CopyTo Flush SaveToFile LoadFromFile "
                           "ReadText WriteText Cancel"),
    "Recordset15": RECORDSET, "Recordset20": RECORDSET, "Recordset21": RECORDSET, "_Recordset": RECORDSET, "Field15": FIELD, "Field20": FIELD, "Field": FIELD,
    "Fields15": {"Item": 0}, "Fields20": {"_Append": 0x60030001, "Delete": 0x60030002},
    "Fields": {"Append": 0x60040001, "Update": 0x60040002, "Resync": 0x60040003, "CancelUpdate": 0x60040004},
    "_Parameter": {"Name": 0x60030000, "Value": 0, "Type": 0x60030004, "Direction": 0x60030006, "Precision": 0x60030008, "NumericScale": 0x6003000a,
                   "Size": 0x6003000c, "AppendChunk": 0x6003000e, "Attributes": 0x6003000f}, "Parameters": {"Item": 0},
    "Property": {"Value": 0, "Name": 0x60020002, "Type": 0x60020003, "Attributes": 0x60020004}, "Properties": {"Item": 0}}

# What arguments are when they are left out, by their place; None is an optional one without a value.
NONE = None
RECORDSET_LEFT_OUT = {
    "AddNew": {0: NONE, 1: NONE}, "Delete": {0: 1}, "GetRows": {0: -1, 1: NONE, 2: NONE}, "Move": {1: NONE}, "Open": {0: NONE, 1: NONE, 2: -1, 3: -1, 4: -1},
    "Requery": {0: -1}, "_xResync": {0: 3}, "Update": {0: NONE, 1: NONE}, "UpdateBatch": {0: 3}, "CancelBatch": {0: 3}, "NextRecordset": {0: NONE},
    "Find": {1: 0, 2: 1, 3: NONE}, "_xSave": {0: NONE, 1: 0}, "GetString": {0: 2, 1: -1, 2: NONE, 3: NONE, 4: NONE}, "Clone": {0: -1}, "Resync": {0: 3, 1: 2},
    "Seek": {1: 1}, "Save": {0: NONE, 1: 0}}
FIELDS_LEFT_OUT = {"_Append": {2: 0, 3: -1}, "Append": {2: 0, 3: -1, 4: NONE}, "Resync": {0: 2}}
COMMAND_LEFT_OUT = {"Execute": {0: NONE, 1: NONE, 2: -1}, "CreateParameter": {0: '""', 1: 0, 2: 1, 3: 0, 4: NONE}}
LEFT_OUT = {
    "Recordset15": RECORDSET_LEFT_OUT, "Recordset20": RECORDSET_LEFT_OUT, "Recordset21": RECORDSET_LEFT_OUT, "_Recordset": RECORDSET_LEFT_OUT,
    "Fields20": FIELDS_LEFT_OUT, "Fields": FIELDS_LEFT_OUT, "Command15": COMMAND_LEFT_OUT,
    "Connection15": {"Execute": {1: NONE, 2: -1}, "Open": {0: '""', 1: '""', 2: '""', 3: -1}, "OpenSchema": {1: NONE, 2: NONE}},
    "_Record": {"MoveRecord": {0: '""', 1: '""', 2: NONE, 3: NONE, 4: -1, 5: 0}, "CopyRecord": {0: '""', 1: '""', 2: NONE, 3: NONE, 4: -1, 5: 0},
                "DeleteRecord": {0: '""', 1: 0}, "Open": {0: NONE, 1: NONE, 2: 0, 3: -1, 4: -1, 5: NONE, 6: NONE}},
    "_Stream": {"Read": {0: -1}, "Open": {0: NONE, 1: 0, 2: -1, 3: NONE, 4: NONE}, "CopyTo": {1: -1}, "SaveToFile": {1: 1}, "ReadText": {0: -1}, "WriteText": {1: 0}}}
HIDDEN = {"_xResync", "_xClone", "_xSave", "Collect", "_NewEnum"}


def plain(name):
    """The header puts ADO into names that would clash with others; the library has them without."""
    return name if name == "_ADO" else name.replace("ADO", "")


def enumeration(body):
    """The names of an enumeration with their values worked out, as the compiler of IDL reads no macros."""
    values, last = [], -1
    body = FAILURE.sub(lambda made: str((0x800a0000 | int(made.group(1), 0)) - 0x100000000), body)
    for part in filter(None, (" ".join(part.split()) for part in body.split(","))):
        name, _, text = (piece.strip() for piece in part.partition("="))
        last = int(text.replace("(int)", "").strip("() "), 0) if text else last + 1
        values.append("%s = %d" % (name, last))
    return ", ".join(values)

