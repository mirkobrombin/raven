# Guest script control

Raven's own msscript.ocx for guest programs, built by `scripts/provision-installer.py` with
MinGW-w64 on the public Windows headers. Programs make it as `MSScriptControl.ScriptControl` to
run scripts of their own in any scripting engine there is. Its objects are the scripting runtime's
dispatch objects, compiled in from [raven-scrrun](../raven-scrrun/README.md) (`object.c`), and
answer both by name and through the tables of their interfaces.

- `main.c`: the class factory, the exports, and what the objects share: errors told to the caller,
  and collections by position or name.
- `control.c`: `ScriptControl` with its properties, the program's objects, `Modules`, `Error`, the
  time a script may take, and the `Error` and `Timeout` events.
- `module.c`: a module, which has an engine of its own, and the site the engine talks to.
- `procedures.c`: `Procedures`, from the type information the engines give of a script.

The modules after the first see its procedures and variables as if they were their own.

Not yet there: the control on a form (it has no window and keeps no properties), and its type
library. Windows has the control for 32-bit programs alone; here 64-bit ones have it too.

`exports.txt` lists the exports. See [LICENSES.md](../../../LICENSES.md).
