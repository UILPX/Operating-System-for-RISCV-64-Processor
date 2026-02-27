# ECE391 OS Showcase (RISC-V)

Course project for **Operating Systems & Memory Management Design (UIUC ECE 391, Fall 2025)**.
This repository contains a teaching OS kernel and userland running on RISC-V/QEMU.

## What This Project Implements

- Kernel/user split with syscall interface
- Process and thread management
- Preemptive multitasking driven by timer interrupts
- Virtual file abstraction and filesystem mounting
- Pipe-based inter-process communication
- User-space utilities (`shell`, `ls`, `cat`, `wc`, `xargs`, `date`, etc.)

## My Main Contributions

I primarily worked on:

- File system path/open/create/delete flow and mountpoint integration
- Pipe implementation and pipe syscall plumbing
- Preemptive multitasking (timer interrupt based scheduling yield)
- User utilities and shell-level usability improvements

Key implementation locations:

- Filesystem manager and mounting: `sys/filesys.c`
- File and pipe syscalls: `sys/syscall.c`
- Pipe UIO backend: `sys/uio.c`
- Timer/preemption path: `sys/timer.c`, `sys/intr.c`, `sys/thread.c`
- User programs: `usr/progs/`

## Architecture Overview

- `sys/`: kernel (traps, interrupts, scheduler, syscalls, devices, FS, memory)
- `usr/`: user-space runtime + command-line utilities
- `util/`: filesystem image tooling (`mkfs_ktfs`)

## Demo Scenarios

- Filesystem:
  - list files with `ls`
  - create/delete files with `touch` / `rm`
- Pipe + shell:
  - run pipelines such as `cat <file> | wc`
- Preemptive multitasking:
  - run multiple processes and observe time-sliced execution
- User utilities:
  - validate core tools (`cat`, `wc`, `xargs`, `date`, `echo`, `ls`)

## Build Prerequisites

- RISC-V GCC toolchain in `PATH`:
  - `riscv64-unknown-elf-gcc`
- QEMU for RISC-V:
  - `qemu-system-riscv64`

## Build & Run

Kernel:

```bash
cd sys
make
make run
```

User programs:

```bash
cd usr
make
```

## Team

- xpliu2 (UILPX)
- xw97 (Toplugma)
- jyli4 (jo-li06)
