# Resume-Oriented Project Summary

## 1) One-Line Description

Built a teaching operating system on RISC-V (QEMU) with process/thread management, syscall interface, filesystem operations, pipe IPC, and user-space utilities.

## 2) Scope and Technical Highlights

- Implemented kernel subsystems across scheduling, traps/interrupts, and device/IO abstraction
- Extended syscall layer for file and IPC operations
- Added pipe-backed communication for shell pipelines
- Integrated timer-driven preemption for multitasking behavior
- Developed and tested user-space command-line tools

## 3) My Ownership Areas

- File system:
  - path parsing and mountpoint-based open/create/delete flows
- Pipe:
  - kernel pipe buffer, synchronization, lifecycle, read/write semantics
  - syscall integration and fd allocation logic
- Preemptive multitasking:
  - timer interrupt scheduling interaction and yield path
- User utilities:
  - command behavior and shell pipeline support

## 4) Evidence in Code

- `sys/filesys.c`
- `sys/syscall.c`
- `sys/uio.c`
- `sys/timer.c`
- `sys/intr.c`
- `sys/thread.c`
- `usr/progs/shell.c`
- `usr/progs/*.c`

## 5) Resume Bullet Candidates (English)

- Built core OS subsystems for a RISC-V teaching kernel, including filesystem operations, pipe IPC, and syscall integration.
- Implemented timer-interrupt-driven preemptive multitasking by wiring timer events to scheduler yield paths.
- Designed and integrated kernel pipe primitives (blocking read/write, synchronization, endpoint lifecycle) to support shell pipelines.
- Developed and validated user-space utilities (`shell`, `ls`, `cat`, `wc`, `xargs`, `date`) to demonstrate end-to-end kernel functionality.

## 6) Resume Bullet Candidates (Chinese)

- 在 RISC-V 教学操作系统中实现文件系统、pipe IPC 与相关系统调用，完成从内核到用户态的功能打通。  
- 基于定时器中断接入抢占式多任务调度路径，实现时间片驱动的线程让出与切换。  
- 设计并实现 pipe 的阻塞读写、同步与端点生命周期管理，支持 shell 管道执行。  
- 开发并验证 `shell/ls/cat/wc/xargs/date` 等用户态工具，形成完整可演示的系统功能链路。
