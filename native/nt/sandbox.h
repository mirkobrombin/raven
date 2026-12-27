#pragma once

#include <ctime>
#include <sys/socket.h>
#include <sys/types.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// True when `inner` is `outer` or lies under it, both spelled alike.
bool within(const std::filesystem::path &inner, const std::filesystem::path &outer);

// What a program may reach of the host's files: nothing but the prefix, unless the person running it granted a file or a folder. The
// program's own folder and the host paths named on the command line are granted at launch; the file dialog, the control panel and the
// prefix's sandbox.conf grant the rest. Granted paths appear under Z: at their host spelling, and the folders above them only lead to
// them: a folder that leads to a grant lists nothing else.
//
// The runtime's own control panel and file dialog are trusted: they come from the runtime's folder, which no program can change, they see
// every host file, and only they may grant one. No other program may write into them, start threads in them or drive their windows.
class Sandbox {
public:
	enum class Access { none, traverse, read, write };
	struct Grant {
		std::filesystem::path host;
		bool write = false;
		// The program the grant is for, by the Windows path of its executable; empty for every program of the prefix.
		std::u16string program;
	};

	// Reads the prefix's sandbox.conf, and again whenever it changes. A line "read PATH" or "write PATH" grants a path to every program,
	// "app-read PROGRAM<tab>PATH" and "app-write PROGRAM<tab>PATH" to one program and the programs it starts, "network off" takes the
	// network away from every program and "app-network-off PROGRAM" from one program and the programs it starts. A line "link SCHEME" lets
	// the Linux desktop hand the prefix SCHEME: addresses (see publish_links). A line "bridge NAME" gives a pipe name to a host bridge.
	void load(const std::filesystem::path &prefix);
	// The program this runtime runs, by the Windows path of its executable, which the grants of one program are matched against.
	void set_program(std::u16string program);
	const std::u16string &running() const { return program; }
	void set_trusted(bool value) { trusted_program = value; }
	// The program whose runtime started this one, as that runtime names it: the program a trusted file dialog serves.
	void set_parent(std::u16string value) { parent_program = std::move(value); }
	const std::u16string &parent() const { return parent_program; }
	// A program whose runtime started this one, directly or through others: its own lines of sandbox.conf apply to this program too, as a
	// Windows program's token goes to the programs it starts.
	void add_creator(std::u16string value);
	bool trusted() const { return trusted_program; }
	// A grant for this run, handed over at launch and to the programs it starts.
	void grant(const std::filesystem::path &host, bool write);
	// A host folder every program reads as part of the system: the runtime's own files and the host's fonts, which stand for the ones
	// Windows ships. Each runtime adds these itself.
	void allow_reading(const std::filesystem::path &host);
	void allow_system_reading();
	// Grants what the person named on the command line of a program started from the host, for this run. A file is the program's from then
	// on, as one chosen in the file dialog is: a second start may pass it to the copy that already runs and end.
	void hand_over(const std::filesystem::path &file);
	// Records a lasting grant in sandbox.conf; only the control panel and the file dialog may.
	bool record(const std::filesystem::path &host, bool write, std::u16string_view program);
	std::vector<Grant> grants() const;
	bool network() const;
	// Whether a program may send to an address: any address while the network is on, and otherwise only the computer's own (loopback
	// and local sockets). A refused address is noted in the log.
	bool reaches(const sockaddr *address, socklen_t length) const;
	// The access the program has to a host path, its symbolic links followed: a granted path or anything under it, a folder that leads to
	// a grant, or nothing.
	Access access(const std::filesystem::path &host) const;
	// Whether every program may write a host path: a "write" line of sandbox.conf grants it, not only a grant for this program or run.
	bool shared(const std::filesystem::path &host) const;
	// Notes a refused path in the prefix's sandbox.log, which the control panel shows.
	void refuse(const std::filesystem::path &host, std::string_view operation) const;
	// Opens a web or mail address with the host's handler, through the desktop portal when there is one: the only addresses that leave
	// the sandbox are http, https, ftp and mailto ones, and only whole, unbroken ones. False when the address is refused or nothing opens it.
	bool open_address(std::string_view address) const;
	// Shows a notification on the Linux desktop, through its notification service, or notify-send when gdbus is not there: a title and a
	// text (UTF-8) under the name of the program. False when nothing could be started to show it.
	bool notify(std::string_view application, std::string_view title, std::string_view text) const;
	// The Linux programs the prefix shows its programs, each as C:\Program Files\Raven\Host\NAME.exe: a line "host-app NAME<tab>ID" of
	// sandbox.conf names the program by its desktop entry.
	struct HostApp {
		std::string name, desktop;
	};
	std::vector<HostApp> host_apps() const;
	// Who opens a kind of file (".txt") or of address ("mailto"): a line "handler KIND<tab>windows", "handler KIND<tab>linux:NAME" or
	// "handler KIND<tab>ask"; empty when no line names it, and a program of the prefix opens it then.
	std::string handler(std::string_view kind) const;
	// The kinds of address the desktop may hand the prefix, by their "link" lines.
	std::vector<std::string> links() const;
	// The printers the prefix shows its programs: a line "printer NAME<tab>TARGET" passes each job sent to NAME, unchanged (as a RAW
	// job), to TARGET: "file:/folder" saves each job as a file there, "cups:QUEUE" hands it to that Linux print queue as raw data.
	struct Printer {
		std::string name, target;
	};
	std::vector<Printer> printers() const;
	// The serial ports the prefix shows its programs: a line "serial COM1<tab>/dev/ttyUSB0" opens that Linux device for COM1. Empty when
	// no line names the port.
	std::string serial_device(std::u16string_view port) const;
	// The host bridge that has a pipe name, as its "bridge" line spells it (see brokered_bridge). Empty for every other pipe.
	std::string bridge(std::u16string_view pipe) const;
	// A desktop entry (x-scheme-handler/SCHEME) for each kind of address the prefix lets the desktop hand it that a program of the prefix
	// registered (HKEY_CLASSES_ROOT\SCHEME with a "URL Protocol" value), and none for the others. Its command opens the address in the
	// prefix with rundll32's ShellExec_RunDLL, as ShellExecute opens it there, with this runtime's window system.
	void publish_links() const;
	// The access another program of the prefix has: the program that started this one, whose files a bridge to a Linux program passes on.
	// With `descendant`, this runtime's program started `other`, directly or through others, so its own lines reach `other` too.
	Access access_as(const std::filesystem::path &host, std::u16string_view other, bool descendant = false) const;
	// Opens host files and addresses with a Linux program the prefix exposes, for the program that started this one: only what that
	// program reaches. False when the program is not exposed or a path is refused.
	bool open_on_host(std::string_view name, const std::vector<std::string> &targets) const;
	// What open_on_host does on the host, for the program `caller`; with `own`, for a runtime started inside its confinement that names
	// its caller: this runtime's program started the caller, and the caller gets only what that program reaches as well.
	bool launch_on_host(std::string_view name, const std::vector<std::string> &targets, std::u16string_view caller, bool own) const;
	// Has the user's mail program write a message: its mailto address and the files that go with it, which this program must reach.
	bool compose_mail(std::string_view address, const std::vector<std::string> &files) const;
	// What compose_mail does on the host, for the program `caller`; `own` as for launch_on_host.
	bool compose_on_host(std::string_view address, const std::vector<std::string> &files, std::u16string_view caller, bool own) const;
	// The launch options a child runtime needs to keep the grants of this run, and the names of this program and its creators; for a
	// trusted child, or from a trusted program, only the name of the program it serves.
	std::vector<std::string> child_options(bool trusted_child) const;

private:
	// Writes the line of a grant, for one program or, without one, for every program.
	bool append(const std::filesystem::path &host, bool write, std::u16string_view program);
	void refresh() const;
	std::filesystem::path directory;
	std::u16string program, parent_program;
	std::vector<std::u16string> creators;
	bool trusted_program = false;
	std::vector<Grant> session, system;
	mutable std::vector<Grant> configured;
	mutable bool network_allowed = true;
	mutable std::vector<HostApp> exposed;
	mutable std::vector<std::pair<std::string, std::string>> handlers;
	mutable std::vector<std::string> schemes;
	mutable std::vector<std::string> bridge_names;
	mutable std::vector<Printer> printer_lines;
	mutable std::vector<std::pair<std::string, std::string>> serial_lines;
	mutable timespec configuration_time{};
	mutable off_t configuration_size = -1;
};

Sandbox &sandbox();

}
