# Command-line tools

The programs a Windows command prompt has beside `cmd.exe`, one program each as Windows has them: `find`, `findstr`, `more` (a
`.com`, as Windows names it), `sort`, `where`, `xcopy`, `attrib`, `timeout`, `choice`, `whoami`, `hostname`, `tasklist`, `taskkill`,
`reg`, `rundll32`, `regsvr32`, `sc`, `net` (also as `net1`), `netsh`, `icacls`, `cacls`, `schtasks`, `wmic`, `ping`, `ipconfig`,
`shutdown`, `expand`, `systeminfo`, `wusa`, `svchost`, the script hosts `cscript` and `wscript`, and the small windowed programs others start:
`notepad`, `explorer` and `winver`. CMake builds each with MinGW for both widths, on the public Windows headers and without a C
runtime; Raven copies them into every prefix's `System32` and `SysWOW64`, and `explorer` and `notepad` into the Windows folder.

They are Raven code written from Microsoft's public description of each tool and from how they behave; no Windows code is used or
consulted, nor the tools of other projects. `tool.h` holds what they share (text, output, the command line split as Windows splits
it, reading input) and `processes.h` the process list `tasklist` and `taskkill` use.

What each does:

- `find`: `/V /C /N /I`, files or the input, the `----------` headings, and ERRORLEVEL 0, 1 or 2;
- `findstr`: `/B /E /L /R /S /I /X /V /N /M /O /P /C: /G: /F:`, its regular expressions (`. * ^ $ [class] [^class] \< \>`), switches run
  together as `/SI`;
- `more`: a screen at a time on a console with Space, Enter and Q, keys from the console when the text comes from a pipe; `/C /S /P
  /Tn +n`;
- `sort`: `/R /+n /C /O`, a stable sort that ignores case;
- `where`: the current folder and `PATH` with `PATHEXT`, `/R`, `$VAR:pattern`, `dir:pattern`, `/Q /F /T`;
- `xcopy`: `/S /E /I /Q /F /L /Y /-Y /H /R /K /C /D[:date] /T /U /A /M /P /W /EXCLUDE:`, and the file-or-folder question;
- `attrib`: `+-R A S H I O`, `/S /D`;
- `timeout`: `/T`, `/NOBREAK`, -1, a count on the console, and refusing redirected input as Windows does;
- `choice`: `/C /N /CS /T /D /M`, ERRORLEVEL the choice's position;
- `whoami` (`/USER`, `/FO`, `/NH`) and `hostname`;
- `tasklist` (`/FI` on IMAGENAME, PID, MEMUSAGE and SESSION; `/FO TABLE | LIST | CSV`; `/NH`) and `taskkill` (`/PID`, `/IM` with
  wildcards, `/FI`, `/T`, `/F`; without `/F` a process's windows are asked to close, and one with no window can only be ended with
  `/F`. Raven's windows belong to the process that made them, so for now `taskkill` sees only its own and another process needs `/F`);
- `rundll32`: `library,entry [arguments]`, the entry's wide form first;
- `regsvr32`: `/u /s /c /n /i[:line]`, with the documented exit codes;
- `reg`: `QUERY` (`/V /VE /S /F /K /D /C /E /T /SE`), `ADD` (`/V /VE /T /S /D /F`), `DELETE` (`/V /VE /VA /F`), `COPY`, `EXPORT` and
  `IMPORT` of `.reg` files, and `/reg:32` and `/reg:64`.
- `sc`: `query`, `queryex`, `qc`, `create`, `config`, `description`, `failure`, `start`, `stop`, `delete` and the like, the exit code being
  the system's error;
- `net`: `start`, `stop`, `pause`, `continue`, `use`, `user`, `localgroup`, `share` and `helpmsg`, exit code 2 when the request failed;
- `netsh`: `http add | delete | show urlacl`, `advfirewall firewall add | set | delete | show rule`, `advfirewall set | show` a profile, and the older `firewall` context, over
  the firewall's objects of `hnetcfg.dll`. The rules are kept where Windows keeps them; the host's own firewall is left alone;
- `icacls` (`/grant[:r] /deny /remove[:g|:d] /inheritance: /setowner /reset /T /C /Q`) and `cacls` (`/E /T /C /G /R /P /D`), one source;
- `schtasks`: `/Create /Query /Change /Run /End /Delete` over the task scheduler's objects;
- `wmic`: an alias or `path` and a class, `where`, `get`, `/value` and `/format:list | csv`, and `process call create`;
- `ping`, `ipconfig` (`/all /flushdns`), `shutdown` and `expand` (cabinets with `-F:` and `-D`, and files of `compress`);
- `systeminfo` (`/FO TABLE | LIST | CSV`, `/NH`): the machine through WMI, as `wmic` reads it;
- `svchost` (also as `TrustedInstaller`): the host of shared services, which runs the `ServiceDll` of the service `-s` names; a service of Windows
  that names none is there to be started and stopped;
- `wusa`: an `.msu` update, whose cabinets go to `dism`; `/quiet`, `/norestart` and `/extract:`;
- `notepad`: a text in the window class and edit control scripts look for, written back in the encoding and with the ends of lines it
  was read with; find, replace, go to a line, print and `/P`;
- `explorer`: a folder, `/select,file`, `/root,`, a file or an address, shown by the desktop's own programs;
- `winver`: the version of Windows programs see;
- `cscript` and `wscript` (one source, `wsh.c`): a script file run in the engine of its language (`.vbs` VBScript, `.js` JScript, or
  `//E:`), made through COM, with the `WScript` object (`Echo`, `Quit`, `Sleep`, `CreateObject`, `Arguments` with `Named` and
  `Unnamed`, the standard streams through the scripting runtime, the script's and the host's names) and the `//B //I //T: //Nologo`
  options; errors are reported as `script(line, column) source: description`. `wscript` shows message boxes. `.wsf` jobs are not
  run yet.
