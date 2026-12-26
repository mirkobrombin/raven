#pragma once

#include "child_process.h"
#include "objects.h"

#include <memory>
#include <string_view>
#include <thread>

namespace raven {

// A console of its own for the programs a terminal starts (CreatePseudoConsole): a host terminal whose keys come from one pipe of the
// program and whose screen goes to another, as the text a terminal sends and gets. The programs in it use it as any terminal.
class PseudoConsole : public KernelObject {
public:
	// Takes copies of the two ends; null when the host gives no terminal.
	static std::shared_ptr<PseudoConsole> open(int columns, int rows, int input, int output);
	PseudoConsole() = default;
	// Hangs up on the programs still in it, and ends the output once it has all been handed on.
	~PseudoConsole() override;
	std::u16string_view type_name() const override { return u"PseudoConsole"; }
	bool resize(int columns, int rows);
	// The terminal a program started in the console gets.
	int terminal() const { return slave; }

private:
	void feed() const;
	void show() const;
	int master = -1, slave = -1, input = -1, output = -1;
	// Nothing is written to it; what waits on its other end sees it close.
	int closing[2] = {-1, -1};
	// The keys and the screen each have a thread, so that a screen nobody reads does not hold up the keys.
	std::thread keys, screen;
	// What the console sends wakes threads of the program that wait for it.
	HostWait waiting;
};

}
