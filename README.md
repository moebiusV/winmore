winmore -- a "less" in its own window, drivable from the shell
===============================================================

Parent: [All Projects](https://moebiusv.github.io/) | Git Repo: [github.com/moebiusV/winmore](https://github.com/moebiusV/winmore) | `git clone https://github.com/moebiusV/winmore`

winmore shows a text file in a chromeless browser window (full screen by default) with the keys of less, and lets a
script or another program drive it: jump to a line, search and highlight, shade line ranges, send keys, and read back
where the person is reading. Under WSL the window opens on the Windows desktop.

    winmore open notes.txt            # opens a full-screen window; q quits, F1 shows the keys
    winmore goto 120                  # drive it from the shell (or from another program)
    winmore search 'error|warn'       # smart-case regex; n / N step through matches
    winmore mark 10-20 yellow         # shade lines
    winmore hl 'TODO' blue            # highlight a regex everywhere
    winmore status --text             # what the window shows right now
    winmore wait                      # block until q is pressed or the window closes

How it works: winmore is one small C program (libc only). Its server half (started automatically, one per window; a single
thread and one poll() loop) serves the viewer page and pushes commands to it over Server-Sent Events; the page posts its
state and key presses back. The page itself (viewer.html) is plain HTML/CSS/JavaScript. Right-to-left
text is laid out with the browser's bidirectional text support.

Build: `./configure && make && make check && make install` (see INSTALL).
Environment: WINMORE_PORT, WINMORE_BROWSER (path to a browser .exe), WINMORE_HTML (alternate viewer page),
WINMORE_PROFILE (Windows path of the window's browser profile; default `%LOCALAPPDATA%\winmore\profile`).

See winmore(1), sshw(1), INSTALL, NEWS. License: GPL-3.0-or-later (COPYING).
Source: https://github.com/moebiusV/winmore   This page: https://moebiusv.github.io/winmore/ (this README, rendered).


Question forms
--------------

For programs and AI assistants on a host: `winmore ask FORM.json --wait` is how to put questions to the person at the desktop and get answers back as JSON (see `man winmore`, "TALKING TO THE PERSON AT THE SCREEN"). Every form with its answers is also kept in the chronicle archive.

    winmore ask questionnaire.json --wait     # a form window; prints the answers as JSON when you submit

`ask` reads a JSON file of questions (radio buttons, checkboxes, free text, 1-5 scales, notes; any question can be required or carry a comment box)
and shows it in a window beside the folder and annotate modes.  The answers are saved as you fill them in, `winmore answers` prints them, and
`ask --wait` returns when the form is submitted (exit 0) or cancelled (3).  Over `sshw` a program on the host asks and you answer on your desktop.
Keys: j k move, 1-9 choose, Space ticks, i writes, s submits, q q cancels.  The format is in winmore(1) (QUESTION FORMS); see examples/questionnaire.json.

Using winmore over ssh
======================

Quick start
-----------

On the machine with the screen (your desktop, or WSL on it), install winmore (`make install`), then, instead of `ssh`:

    sshw myserver                     # a shell on myserver, just as ssh would give you (terminal, ~/.ssh/config, keys: all as usual)
    myserver$ winmore open notes.txt  # the window appears on your desktop; notes.txt, git, filters and the model stay on myserver
    myserver$ winmore goto 120        # drive it from the host's shell, exactly as at home
    myserver$ exit                    # closes the window's connection too

`sshw` takes whatever ssh takes: `sshw -p 2222 -i key user@host`, `sshw -J jump host`, `sshw -A host`, `sshw -t host top`, and a command:
`sshw host 'winmore open --wait -N /var/log/syslog'` (`--wait` keeps the session open until you quit the window; without it the session
ends as soon as the window is up, and the window then has nothing behind it). Put `alias ssh=sshw` in your shell if you like. You
authenticate once, as always; the windows and their port forwards then come and go without asking again.

The first time you connect to a host that has no winmore, sshw uploads one (about 3.5 MB, to ~/.cache/winmore/remote/ on the host; later
sessions find it there) and puts it first on the PATH of the shell it starts. Nothing is installed system-wide. When you leave, the
connection closes, any window still open goes dead, and its server on the host exits within a minute (unsaved edits are never kept, as
with vim; write with :w first).

What it needs
-------------

  - On the desktop: winmore, OpenSSH 6.7 or later, and the browser winmore already uses. Under WSL run sshw inside WSL.
  - On the host: sshd allowing forwarding (the default; see Troubleshooting) and a POSIX-like login shell (bash, zsh, sh; not fish or csh).
  - For the upload: a static winmore for the host's platform, kept in an archive with one binary per OS and machine, named as `uname -sm`
    prints it with the space made a hyphen (Linux-x86_64, Linux-aarch64, Darwin-arm64). `make` builds one for the machine it runs on
    (needs libc.a and libsqlite3.a) into remote/OS-MACHINE/winmore, and `make install` puts it under the data directory.
  - For any other platform the archive fills itself: the first time you connect to such a host, if it has a C compiler (cc, gcc or clang,
    with the sqlite3 headers and static libraries), sshw sends it the sources, builds winmore there, copies the result back into
    ~/.local/share/winmore/remote/OS-MACHINE/winmore, and uses it; the next host of that kind is just an upload. You can also drop a
    binary into the archive yourself. With neither, the shell still starts and sshw says that winmore is not available there.

How it works
------------

sshw opens one ssh connection that stays up for the session (ControlMaster), and forwards a private unix socket from the host back to a
small relay process on your desktop. The host's shell gets $WINMORE_BELL naming that socket. `winmore open` on the host starts its server
next to the file as always; having no screen, it "rings the bell" instead of launching a browser, and the relay then adds a port forward
through the same connection (`ssh -O forward`) and opens the window on your desktop. The forward is removed when the host's server goes
away, and the whole arrangement when the shell exits.

Security
--------

Every winmore server (at home or on a host) holds a random secret, kept in ~/.cache/winmore/ports/PORT (mode 0600), and refuses all
requests but /ping without it, so other users of a shared host, and web pages, cannot drive your servers (which can write files and run
filters). The command line reads the secret from that file; the window is opened on an address carrying it, which it trades for a cookie.

Troubleshooting
---------------

  - "no window can be opened from this ssh session; reconnect with `winmore ssh HOST`":
    you ran winmore in a plain ssh session. Use sshw (or `winmore ssh HOST`) to connect.
  - "the ssh session's window helper did not answer": the sshw on your desktop that started this shell has ended, or its relay died (look
    at the relay.log in $XDG_RUNTIME_DIR/winmore/ or /tmp/winmore-UID/).
  - "ssh could not forward the port": sshd on the host refuses forwarding; check AllowTcpForwarding and AllowStreamLocalForwarding in its
    sshd_config (both default to yes).
  - "no browser found on the desktop": set WINMORE_BROWSER on your desktop to a Chromium-based browser (as for local use).
  - "cannot find viewer.html": the binary was copied without its page.  Put viewer.html in ~/.local/share/winmore/ (or beside the binary), or set
    WINMORE_HTML.  sshw uploads its own copy when the host's winmore cannot find a page.
  - "I have none for Linux aarch64": see "What it needs" above for adding a binary for that platform.
  - A window you opened by hand says "forbidden: missing or wrong secret": use the address winmore printed. It ends in ?t=SECRET, which
    is what lets the page in. (The secret is also in ~/.cache/winmore/ports/PORT.)
  - Which winmore am I running on the host? `command -v winmore` inside the session: under ~/.cache/winmore/remote/ it is the uploaded
    one; otherwise it is the host's own, which sshw left alone because `winmore --features` printed "bell".


Editing, history and the rest
=============================

Editing: with a real file open, v / V (or dragging) select text; y d c p act on it, u undoes, :w writes (atomically, and not
if the file changed on disk meanwhile). `winmore edit`, `winmore undo` and `winmore write` do the same from the shell.

Windows: every `winmore open FILE` starts its own server on a free port and opens its own window, so opening never disturbs another
window; `winmore windows` lists them, a file already open is not opened twice (`--new` forces it), and with several windows open
commands ask which one (or use `--port N`).

Reverting: every write keeps the file it replaces, so `winmore history` lists the earlier versions and `winmore revert [N]` puts one
back (a revert can itself be reverted). Unsaved edits are never kept: quitting the window discards them, as quitting vim does.

Annotations and filters: in visual mode `n` saves a note on the selection (in ~/.local/share/winmore/winmore.db; :annotations lists them,
]a / [a visit them); `:'<,'>!sort`, `:'<>!tr a-z A-Z`, `:%!fmt` replace text with the output of a shell command (one undo step).
Needs libsqlite3 (libsqlite3-dev).

Revising: mark text while reading (visual mode: n note, s slop, K keep), then `gr` asks a model (`claude -p`) to address the open notes;
review the proposed changes in place (n N next, y accept, q reject, c your own wording, Enter finish, Esc cancel). Accepted changes
are one undo step, and the file is written and committed if it was clean. `winmore backend claude|api` switches the model backend.
(Over ssh, `claude` must be installed and logged in on the host, since that is where the model is run from.)
