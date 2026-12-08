# Run the tests on Linux: WSL (x64) and the Raspberry Pi (ARM64)

> [!info] What you'll accomplish
> 🔑 **Reach the Pi from WSL** over the Ethernet cable, with a key instead of a password.
>
> 📤 **Copy the checkout** to WSL and the Pi with one script, once or every second while you work.
>
> 👀 **Run `devenv` on each Linux machine**, so a save on Windows rebuilds and reruns the tests on x64 Linux and ARM64 Linux about a second later.
>
> 🔍 **Know what each machine catches** that Windows can't: 64-bit `long`, unsigned `char`, and 16 KB pages.

This is a reference page for every lesson, not a numbered step. Lessons show POSIX reds as "expected, not run" because a Windows machine can't run `posix.c`; this page is how you run them.

**Prerequisites.** [Lesson 00](00-bootstrap-tutorial.md) on Windows: `devenv.exe` runs your tests on every save. WSL with Ubuntu, and a Raspberry Pi with SSH enabled, plugged into the PC's Ethernet port. The POSIX code from Lessons 00 and 01 has to exist before Linux can build anything; §3 lists what's missing in your checkout today.

## The three machines

What these machines reported when this page was written:

| | Windows PC | WSL | Raspberry Pi 5 |
| --- | --- | --- | --- |
| Architecture | x64 | x86_64 | aarch64 (ARM64) |
| OS | Windows 11 | Ubuntu 24.04 | Debian 13 (Raspberry Pi OS) |
| Compiler | MSVC (`cl`) | gcc 13.3 | gcc 14.2 |
| Platform file | `msvc.c` | `posix.c` | `posix.c` |
| Address | — | `wsl` | `192.168.0.10` on the `Ethernet` adapter; the PC is `192.168.0.2` |
| Where the code lives | `C:\Users\andres\Development\engine`, **the only copy you edit** | `~/engine`, a copy | `~/engine`, a copy |

You edit one checkout, on Windows. A script copies it to the two Linux machines, and each machine runs its own `devenv` on its own copy. That's the same rule as on Windows: `devenv` is the only program you start, and a save is a build.

**Why a copy, and not WSL building straight from `/mnt/c`:** WSL can see the Windows checkout at `/mnt/c/Users/andres/Development/engine`, but building there goes wrong in three ways:

- **Both `devenv`s would share `out/`.** The platform tests create and delete files under `out/platform_test`. Two test programs doing that in one folder at the same time make each other fail.
- **The repository root has a `build/` folder.** Lesson 00's POSIX builder writes its program to `./build`, and the compiler can't write a file where a folder is. The copy leaves that folder out.
- **`/mnt/c` is slow for Linux programs**, and `devenv` reads file times from it four times a second.

## 1. Reach the Pi from WSL

Windows can already reach the Pi: its `Ethernet` adapter has the fixed address `192.168.0.2`, and the Pi's `eth0` has the fixed address `192.168.0.10`. WSL is behind its own network address translation, so it reaches the Pi through Windows. Two things don't work from WSL, though:

- **The name.** The Pi's hostname is `raspberrypi5`, so Windows finds it as `raspberrypi5.local`. Your Windows `~/.ssh/config` has an entry for `raspberrypi.local`, which matches no machine. And WSL can't resolve `.local` names at all, because those are answered by multicast on the Ethernet link, which WSL's network doesn't see. So WSL uses the address.
- **The key.** WSL has its own `~/.ssh/id_ed25519`, and the Pi doesn't accept it yet (observed: `Permission denied (publickey,password)`).

Open a WSL terminal (`wsl` in any Windows terminal). Create or open `~/.ssh/config` **inside WSL** and add:

```text file:~/.ssh/config (WSL)
Host pi
    HostName 192.168.0.10
    User andres
    # Fail fast when the cable is out, instead of hanging the sync.
    ConnectTimeout 3
    # Reuse one connection for every copy in the watch loop (§4).
    ControlMaster auto
    ControlPath ~/.ssh/cm-%r@%h:%p
    ControlPersist 10m
```

Then copy WSL's public key to the Pi. It asks for the Pi password once:

```sh
ssh-copy-id pi
```

Expect `Number of key(s) added: 1`.

**Checkpoint.** Run `ssh pi uname -m`. Expect `aarch64` and no password prompt.

**Optional, on Windows:** in the Windows `C:\Users\andres\.ssh\config`, change `HostName raspberrypi.local` to `HostName raspberrypi5.local` (Windows resolves that name), or add the same `Host pi` block as above. Then `ssh pi` also works from PowerShell.

**If the Pi's address ever changes,** this finds it from PowerShell. The Pi's network card starts with `2C-CF-67`:

```powershell
Get-NetNeighbor -InterfaceAlias Ethernet -AddressFamily IPv4 | Where-Object State -ne Unreachable
```

## 2. Copy the checkout

Create `sync_linux.sh` in the repository root. It copies everything a build needs and leaves out Windows build output, the Git database, and folders no build reads:

```sh file:sync_linux.sh
#!/bin/sh
# Copy this checkout to WSL (~/engine) and to the Raspberry Pi (pi:engine).
# Run it in WSL, from the repository root:
#   sh sync_linux.sh          copy once
#   sh sync_linux.sh watch    copy every second, until Ctrl+C
set -e

# The checkout this script lives in, as WSL sees it (/mnt/c/...).
SOURCE="$(cd "$(dirname "$0")" && pwd)/"

copy_to() {
    # --delete mirrors deleted files. Excluded paths are never deleted on the
    # target, so the target's own out/, build, and devenv survive every copy.
    rsync -a --delete \
        --exclude='.git/' --exclude='/out/' --exclude='/build' --exclude='/devenv' \
        --exclude='*.exe' --exclude='*.com' --exclude='*.pdb' --exclude='*.ilk' --exclude='*.obj' \
        --exclude='*.dll' --exclude='*.lib' --exclude='*.exp' --exclude='*.lnk' \
        --exclude='x64/' --exclude='.vs/' --exclude='*.user' \
        --exclude='/tutorials/' --exclude='/raddbg/' --exclude='/sublime/' --exclude='/archive/' \
        --exclude='/Xelu_Free_Controller&Key_Prompts/' --exclude='/GLTF format/' \
        "$SOURCE" "$1"
}

copy_all() {
    copy_to "$HOME/engine/"
    # Keep going without the Pi: WSL's copy is still useful.
    copy_to "pi:engine/" || echo "sync_linux: couldn't copy to the Pi"
}

copy_all
if [ "$1" = "watch" ]; then
    while true; do
        sleep 1
        copy_all
    done
fi
```

What to notice:

- **`-a` keeps file times.** Each Linux `devenv` decides to rebuild by summing the times of its `.c` and `.h` files, as on Windows. A copied file keeps its Windows time, so a save on Windows changes the sum on Linux.
- **`--delete` mirrors deletions, except for excluded paths.** The Linux machines' own `out/`, `./build`, and `./devenv` match an exclude, so a copy never removes them.
- **The script must have Unix line endings.** A shell reads the `\r` of a Windows line ending as part of each command. Save `sync_linux.sh` (and Lesson 00's `build.sh`) with LF endings: in Sublime Text, *View → Line Endings → Unix*. Add `*.sh text eol=lf` to `.gitattributes` so Git checks them out that way too.
- **A folder a later lesson reads from must not be excluded.** Lesson 20 moves the models from `GLTF format/` to `assets/space_kit/`, which is copied. If a lesson starts reading from `Xelu_Free_Controller&Key_Prompts/`, remove that line.

**Checkpoint.** In WSL, from the repository root (`cd /mnt/c/Users/andres/Development/engine`), run `sh sync_linux.sh`. Then:

```sh
ls ~/engine
ssh pi ls engine
```

Both list `build.c`, `devenv.c`, `memory`, `memory_test`, `platform.h`, and `posix.c`, and no `.exe`, `tutorials`, or `out`. Observed on WSL: 76 files, 544 KB, and an unchanged copy takes about 0.2 s. (The copy to the Pi has not been run: it needs §1's key.)

## 3. The POSIX code each machine needs

Linux runs the POSIX halves of the same files Windows uses. In your checkout today, none of them can build a test yet:

| What | Written in | In your checkout now |
| --- | --- | --- |
| `build.sh`, which compiles `devenv.c` | [Lesson 00 §5](00-bootstrap-tutorial.md#5.%20The%20bootstrap%20script%3A%20the%20only%20compiler%20command%20you%20type) | missing |
| `devenv.c`'s POSIX half: `directory_stamp` with `opendir`, `COMPILE_BUILDER` with `cc` | [Lesson 00 §7](00-bootstrap-tutorial.md#7.%20%60devenv%60%3A%20save%20a%20file%2C%20see%20the%20tests%20run) and [§8](00-bootstrap-tutorial.md#8.%20From%20any%20terminal%2C%20without%20waiting%20for%20%60vcvars64.bat%60) | an empty `#else` |
| `build.c`'s POSIX `COMPILE_TESTS`, ending in `posix.c` | [Lesson 00 §4](00-bootstrap-tutorial.md#4.%20Write%20the%20builder) and [Lesson 01 §1.4](01-platform-layer-tutorial.md#1.4%20Add%20the%20test%20file%20to%20the%20build) | an empty `#else` |
| `posix.c` | [Lesson 01](01-platform-layer-tutorial.md), the POSIX snippet next to each Windows one | stubs |

Write the first three before you go on: they're short, and they're what lets Linux build at all. `posix.c` can stay stubs: its tests fail by assertion, which is what Lesson 01's reds expect.

Two things in today's `posix.c` stop the build before any test runs. When you get to them, they're the first errors you'll see (observed with gcc 13 on WSL):

- `error: conflicting types for 'platform_path'`: `posix.c` still has the old `(PathView, char *, size_t, Error *)` parameters. Use `platform.h`'s `(PathView path, CharBuffer buffer, Error *err)`.
- `undefined reference to 'reserve_pages'` (expected at link time): line 21 is spelled `reserved_pages`.

## 4. Start `devenv` on each Linux machine

The first time, and whenever `devenv.c` changes, build `devenv` on each machine. Stop that machine's `devenv` first, as on Windows. Then leave each one running in its own terminal.

**WSL**, in a WSL terminal:

```sh
cd ~/engine
./build.sh
./devenv
```

**The Pi**, from a WSL terminal (`-t` gives the remote program a terminal, so Ctrl+C reaches it):

```sh
ssh -t pi 'cd engine && ./build.sh && ./devenv'
```

Later, when only the engine's sources change, start them without `./build.sh`: `cd ~/engine && ./devenv`, and `ssh -t pi 'cd engine && ./devenv'`.

> [!success] Checkpoint
> Each `devenv` builds on its first poll and runs the tests. With Lesson 00's bootstrap test, expect the same lines on both machines:
>
> ```text
> ==== build ====
> [==========] Running 1 test cases.
> [ RUN      ] Bootstrap.RunsATest
> [       OK ] Bootstrap.RunsATest
> [==========] 1 test cases ran.
> [  PASSED  ] 1 tests.
> ==== PASS ====
> ```
>
> Observed: the test lines, built from `test_main.c` and `bootstrap_test.c` with Lesson 00's POSIX flags, on WSL (x86_64) and on the Pi (aarch64), with no warnings. The `====` lines come from `devenv`, whose POSIX half you haven't written yet.

### Keep the copies current while you work

In one more WSL terminal, from the repository root:

```sh
sh sync_linux.sh watch
```

Now save a file on Windows. About a second later the copy runs, each Linux `devenv` sees a new sum, and all three machines rebuild and rerun the tests. Prove it: break `Bootstrap.RunsATest` (`ASSERT_EQ(3, 1 + 1)`) and save. Expect `FAIL` in all three terminals. Put it back.

**One window instead of three (optional).** WSL has tmux. From the repository root in WSL, this opens the sync loop and both `devenv`s side by side, after the first-time `./build.sh` on each machine:

```sh
tmux new-session -s linux 'sh sync_linux.sh watch' \; split-window -h 'cd ~/engine && ./devenv' \; split-window -v 'ssh -t pi "cd engine && ./devenv"'
```

Stop it with `tmux kill-session -t linux`, or press Ctrl+C in each pane.

## 5. What each machine catches

The point of three machines is the differences between them. The WSL and Pi columns and Windows' `sizeof(long)` were observed on these machines; Windows' `char` is MSVC's documented default ([data type ranges](https://learn.microsoft.com/en-us/cpp/cpp/data-type-ranges); `/J` makes it unsigned):

| | Windows (MSVC) | WSL (gcc, x86_64) | Pi (gcc, aarch64) |
| --- | --- | --- | --- |
| `sizeof(long)` | 4 | 8 | 8 |
| `char` | signed | signed | **unsigned** (`__CHAR_UNSIGNED__` is defined) |
| `getconf PAGESIZE` | — | 4096 | **16384** |
| Platform code | `msvc.c` | `posix.c` | `posix.c` |

- **WSL** is the first place `posix.c` runs, and gcc warns about things MSVC doesn't. A `long` that held a size on Windows holds twice as much here ([MSVC data type ranges](https://learn.microsoft.com/en-us/cpp/cpp/data-type-ranges)), so use `size_t`, `int32_t`, and `uint64_t`, as the lessons do.
- **The Pi** is a different processor. A lexer that stores a byte in a `char` and compares it with a negative value behaves differently when `char` is unsigned. And a page is 16 KB, so any code or test that assumes 4096 fails here. Lesson 01's `Pages` tests ask `page_size()` instead, which is why they hold on all three.

## Common failures

- **`ssh: connect to host 192.168.0.10 port 22: Connection timed out`**: the cable is out, the Pi is off, or Windows' `Ethernet` adapter lost its fixed address `192.168.0.2`. In PowerShell, `Get-NetIPAddress -InterfaceAlias Ethernet` shows it, and §1's `Get-NetNeighbor` shows the Pi.
- **`Could not resolve hostname pi`**: the `Host pi` block is in the Windows config, not WSL's, or you're running `ssh` from PowerShell. Observed when WSL has no `pi` entry.
- **`Permission denied (publickey,password)`**: run `ssh-copy-id pi` from WSL (§1).
- **`WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED!`**: you reinstalled the Pi. Run `ssh-keygen -R 192.168.0.10` in that terminal's environment (WSL or Windows), then connect again.
- **`./build.sh: cannot execute: required file not found`** or **`set: Illegal option -`**: the script has Windows line endings (both observed). Save it with LF endings and copy again.
- **A `devenv` never rebuilds after a save**: `sync_linux.sh watch` isn't running, or that `devenv` was started outside `~/engine`. Run `sh sync_linux.sh` once and check that the file you changed has the new contents with `ssh pi cat engine/<file>`.
- **The compiler can't write `build` because it's a directory**: you're building in `/mnt/c`, not in `~/engine`.

## Sources and further reading

- Microsoft, [Accessing network applications with WSL](https://learn.microsoft.com/en-us/windows/wsl/networking). It describes the default NAT mode, which is why WSL reaches the Pi through Windows, and the optional mirrored mode. It doesn't mention `.local` names; that WSL can't resolve them here was observed (`getent hosts raspberrypi5.local` finds nothing).
- [rsync manual](https://download.samba.org/pub/rsync/rsync.1): `--archive` is `-rlptgoD`, which includes `--times`; read FILTER RULES for anchoring and `--delete-excluded` for the opposite of the default. Observed in a scratch copy: `--exclude=/build` skipped the root `build` but still copied `memory/build`, and `--delete` removed a stale file while the excluded `devenv`, `build`, and `out/` survived.
- OpenSSH, [`ssh_config(5)`](https://man.openbsd.org/ssh_config), entries `ControlMaster`, `ControlPath`, and `ControlPersist`: one connection reused by every copy in the watch loop.
- Microsoft, [Data type ranges](https://learn.microsoft.com/en-us/cpp/cpp/data-type-ranges): `long` is 4 bytes in MSVC.
