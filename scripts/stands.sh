#!/bin/bash
# stands.sh PID: where every task of the process and of its children stands
walk() { echo "$1"; for t in /proc/$1/task/*; do for c in $(cat $t/children 2>/dev/null); do walk $c; done; done; }
for p in $(walk $1 | sort -un); do
	echo "=== process $p $(tr '\0' ' ' < /proc/$p/cmdline)"
	for t in /proc/$p/task/*; do echo "task ${t##*/} $(cut -d' ' -f3 $t/stat) $(cat $t/comm) wchan=$(cat $t/wchan 2>/dev/null) syscall=$(cat $t/syscall 2>/dev/null)"; done
	timeout 90 gdb -nx -batch -ex "set pagination off" -ex "thread apply all -q bt 22" -ex "thread apply all -q info registers rip rsp r8 r10 r11 rax rcx" -p $p 2>&1 | grep -v "^\[New\|^warning"
done
