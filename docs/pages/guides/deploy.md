---
title: Ship a guarded program
description: Install the WeaveC runtime with your program, choose an rpath or a static link, collect reports from production, and name their stack frames afterwards.
lead: A guarded program needs one library beside it. This covers how to ship that, and what to do when a program stops on someone else's machine.
keywords: [production, release, Docker, rpath, runtime library, LD_LIBRARY_PATH, hardening]
---

## Before you ship

Five things to know before you decide:

- **A caught bug is a crash.** The bad access does not happen, but whoever can trigger it can stop the program, again and again. Run it under something that restarts it, and look at each report.
- **Some bugs get past the guards.** [What can get past](/reference/guarantees/#what-can-get-past-the-guards) is a short list. Read it against what an attacker of your program controls.
- **Not everything in the process is checked.** Libraries that another compiler built are not, and neither are unsafe regions. [Leave a record](/guides/unsafe/#keep-count) of the regions, and rebuild the libraries that handle input.
- **It costs time and memory.** [Measure](/guides/performance/) under your own load, with the pauses of its sweeps.
- **Only the latest release gets security fixes,** while WeaveC is at version 0.x. Plan to update.

:::caution[If the runtime cannot start, nothing is checked]
The runtime reserves a large range of addresses when the program starts. If the system refuses, the program runs with no checks at all, and says so once on standard error:

```text
weavec: warning: the shadow memory could not be reserved; memory accesses are not checked
```

`ulimit -v` and systemd's `LimitAS=` cause this. Test the program under the limits it will have in production, and raise an alarm on that line.
:::

## Ship the runtime with it

A program WeaveC links loads `libweavec_rt` when it starts, and looks for it where the toolchain was. On another machine, put the library where the program can find it.

**Beside the program.** Link with a path relative to the program, and copy the library:

```sh
weavec-cc -O2 server.c -o server -fweavec-rpath='$ORIGIN/../lib'
cp /opt/weavec/lib/weavec/libweavec_rt.so.* dist/lib/
```

On macOS use `@loader_path` in place of `$ORIGIN`, and copy `libweavec_rt.*.dylib`. The quotes keep the shell from expanding `$ORIGIN`.

**In a system package.** Install the library in a directory the loader already searches, and link with `-fno-weavec-rpath`.

**In the program itself.** On Linux, `-static` links the runtime in with everything else:

```sh
weavec-cc -O2 -static server.c -o server
```

If the library is missing, the program does not start:

```text wrap
./server: error while loading shared libraries: libweavec_rt.so.49: cannot open shared object file: No such file or directory
```

Ship the library from the same toolchain that built the program.

## When it stops

A failed check prints a report on standard error and ends the process with a signal: `SIGILL` on x86-64, `SIGTRAP` on Arm. A service manager sees a crash and can restart the program. The bad access has not happened.

A program that handles that signal and jumps back into its own code is not stopped. Check your crash handler: it may log and clean up, but it must let the process end.

Send reports somewhere you will see them:

```ini title="server.service"
[Service]
ExecStart=/opt/server/bin/server
Environment=WEAVEC_RT_REPORT_LOG=/var/log/server/weavec.log
Environment=WEAVEC_RT_REPORT_FORMAT=json
Restart=on-failure
```

Without the log, reports are in the service's journal with the rest of its errors.

A report holds source paths, stack frames and the addresses of live memory, which is what an attacker needs to get past address randomization. Two things keep it private:

- **Keep descriptor 2 for errors.** Reports go to it whatever it is. If a daemon closes its standard streams and then accepts a connection, that socket can become descriptor 2, and the client gets the report. Open `/dev/null` in their place, or set `WEAVEC_RT_REPORT_LOG`.
- **Do not send standard error to users,** as some CGI setups do.

## Read a report from the field

The first line always has the file and line. The stack below it needs the toolchain to name its frames, and a production machine does not have one, so it shows modules and offsets:

```text
weavec: heap-buffer-overflow at vec.c:9:43: read of 4 bytes at 0x76c780000010
    #0 0x55cc35694494 in ? (/opt/server/bin/server+0x1494)
```

Copy the log to a machine with the toolchain and the same binaries at the same paths, and name them there:

```console
$ weavec-cc --weavec-symbolize weavec.log
weavec: heap-buffer-overflow at vec.c:9:43: read of 4 bytes at 0x76c780000010
    #0 0x55cc35694494 in get vec.c:9:43
```

This reads the text form. A JSON report from such a machine has the `module` and `offset` of each frame, and no names. Give those to `addr2line` or `llvm-symbolizer` ([issue 109](https://github.com/weavefoundry/weavec/issues/109)):

```sh
addr2line -Cfe server 0x1494
```

So keep the unstripped binary of every release. On macOS keep its `.dSYM` too.

## Tune it for production

The defaults are meant for production. Three settings are worth knowing:

| Setting                                                                | Effect                                                                                                                                       |
| ---------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------- |
| [`WEAVEC_RT_HEAP_STACKS=0`](/reference/runtime/#weavec_rt_heap_stacks) | Stops recording where each block was allocated and freed. Saves CPU time in programs that allocate a lot, and heap reports lose those stacks |
| [`WEAVEC_RT_QUARANTINE`](/reference/runtime/#weavec_rt_quarantine)     | Trades memory for fewer sweeps, or the reverse                                                                                               |
| [`WEAVEC_RT_SWEEP_SIGNAL`](/reference/runtime/#weavec_rt_sweep_signal) | Moves the sweep to another signal, if your program uses `SIGPWR` on Linux                                                                    |

None of them weakens what is checked.

## Children, privileges and core dumps

- **After `fork`,** the child is guarded as its parent was. A failed check ends the child alone.
- **A set-user-ID or set-group-ID program** is guarded too. It ignores `WEAVEC_RT_REPORT_LOG`, and leaves its stack frames without names. But whoever runs it chooses its limits, so its start [can be made to fail](#before-you-ship). Have such a program check `getrlimit(RLIMIT_AS)`, and refuse to run under a limit.
- **A core dump** grows by about 8 MB for a small program. The range of addresses that the runtime reserves is not written out, only the parts in use.

## Containers and sandboxes

- The runtime reserves a large range of addresses and uses little of it. Limit memory with cgroups, as container runtimes do, and not with `ulimit -v`, which can leave the program [unchecked](#before-you-ship).
- On Linux a sweep reads `/proc/self` and signals the program's own threads. In a sandbox that allows neither, sweeps cannot finish. Freed memory is then never reused, and a busy server grows until it is stopped. Run with `WEAVEC_RT_STATS=1` under the sandbox you ship, and look for `recycled slots`.
