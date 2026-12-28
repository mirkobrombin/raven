#pragma once

namespace raven {

// Said by a process as the last thing before it ends: another process takes its memory over and gives it back to the system. The kernel
// tells who waits for a process only once its memory is gone, which takes milliseconds for a runtime that mapped a program, its
// libraries and its windows; the heir's end is waited for by nobody. It holds no descriptor of the process and ends right after it.
void leave_memory_to_heir();

}
